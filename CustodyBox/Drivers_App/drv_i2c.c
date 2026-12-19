/**
 * @file    drv_i2c.c
 * @brief   Register-level I2C1 master (CMSIS only, no HAL).
 *
 * Clock: PCLK1 = 16 MHz (HSI, no prescaler).
 *
 *   Fast mode, DUTY = 0:  T_high = CCR * T_pclk,  T_low = 2 * CCR * T_pclk
 *   f_SCL = 16 MHz / (3 * CCR)
 *   CCR = 14  ->  381 kHz, the nearest value that does not exceed 400 kHz
 *                 (CCR = 13 would give 410 kHz, outside the fast-mode limit)
 *
 *   TRISE = (300 ns max rise time / 62.5 ns) + 1 = 5.8 -> 5
 *
 * Read sequences follow the reference manual (RM0383) exactly, because the
 * F4's first-generation I2C peripheral must be told to NACK the last byte
 * BEFORE that byte finishes arriving. Getting the order wrong does not fail
 * loudly: the slave keeps sending, STOP is never issued, and the bus locks.
 */

#include "drv_i2c.h"
#include "drv_timer.h"
#include "stm32f4xx.h"
#include <stddef.h>

#define PIN_SCL           ((uint32_t)8U)     /* PB8 */
#define PIN_SDA           ((uint32_t)9U)     /* PB9 */
#define I2C_AF4           ((uint32_t)4U)

#define MODE_OUTPUT       ((uint32_t)0x01U)
#define MODE_ALTERNATE    ((uint32_t)0x02U)
#define FIELD_2BIT_MASK   ((uint32_t)0x03U)
#define FIELD_4BIT_MASK   ((uint32_t)0x0FU)
#define PUPD_PULLUP       ((uint32_t)0x01U)
#define SPEED_HIGH        ((uint32_t)0x02U)

#define I2C_FREQ_MHZ      ((uint32_t)16U)
#define I2C_CCR_400K      ((uint32_t)14U)
#define I2C_TRISE_400K    ((uint32_t)5U)

/* Longest any single wait may take. One byte at 381 kHz is ~24 us, so 2 ms
 * only expires if something is genuinely wrong on the bus.              */
#define I2C_TIMEOUT_US    ((uint32_t)2000U)

#define DIR_WRITE         ((uint8_t)0U)
#define DIR_READ          ((uint8_t)1U)

/* ------------------------------------------------------------------------- */
/* Pin configuration and bus recovery                                         */
/* ------------------------------------------------------------------------- */

static void pin_mode(uint32_t pin, uint32_t mode)
{
    GPIOB->MODER &= ~(FIELD_2BIT_MASK << (pin * 2U));
    GPIOB->MODER |=  (mode << (pin * 2U));
}

/**
 * @brief Free a bus left stuck by an interrupted transfer.
 *
 * If the MCU resets in the middle of a read, the slave may still be holding
 * SDA low, waiting to finish its byte. The I2C peripheral cannot generate a
 * START on a bus it sees as busy, so the fix has to be done by hand: toggle
 * SCL as a plain GPIO until the slave shifts its byte out and lets go, then
 * issue a STOP. Nine clocks are always enough for one byte plus its ACK.
 */
static void bus_recover(void)
{
    uint32_t i;

    GPIOB->OTYPER |= ((uint32_t)1U << PIN_SCL) | ((uint32_t)1U << PIN_SDA);
    GPIOB->BSRR    = ((uint32_t)1U << PIN_SCL) | ((uint32_t)1U << PIN_SDA);
    pin_mode(PIN_SCL, MODE_OUTPUT);
    pin_mode(PIN_SDA, MODE_OUTPUT);
    drv_timer_delay_us(10U);

    for (i = 0U; (i < 9U) && ((GPIOB->IDR & ((uint32_t)1U << PIN_SDA)) == 0U); i++)
    {
        GPIOB->BSRR = (uint32_t)1U << (PIN_SCL + 16U);   /* SCL low  */
        drv_timer_delay_us(5U);
        GPIOB->BSRR = (uint32_t)1U << PIN_SCL;           /* SCL high */
        drv_timer_delay_us(5U);
    }

    /* STOP condition: SDA rises while SCL is high. */
    GPIOB->BSRR = (uint32_t)1U << (PIN_SDA + 16U);
    drv_timer_delay_us(5U);
    GPIOB->BSRR = (uint32_t)1U << PIN_SDA;
    drv_timer_delay_us(5U);
}

/* ------------------------------------------------------------------------- */
/* Bounded waits                                                              */
/* ------------------------------------------------------------------------- */

static bool wait_sr1(uint32_t mask)
{
    const uint32_t start = drv_timer_now_us();
    bool           ok    = true;

    while ((I2C1->SR1 & mask) == 0U)
    {
        if (drv_timer_is_expired(start, I2C_TIMEOUT_US))
        {
            ok = false;
            break;
        }
    }

    return ok;
}

/** @brief Abort the transaction and leave the bus released. */
static void abort_transfer(void)
{
    I2C1->CR1 |= I2C_CR1_STOP;
    I2C1->SR1 &= ~I2C_SR1_AF;
}

/** @brief Generate START and send the address byte. */
static drv_i2c_status_t begin(uint8_t addr7, uint8_t dir)
{
    const uint32_t start = drv_timer_now_us();

    /* The previous STOP clears itself in hardware. Starting again before it
     * has done so makes the new START silently disappear.                */
    while (((I2C1->CR1 & I2C_CR1_STOP) != 0U) || ((I2C1->SR2 & I2C_SR2_BUSY) != 0U))
    {
        if (drv_timer_is_expired(start, I2C_TIMEOUT_US))
        {
            return DRV_I2C_BUSY;
        }
    }

    I2C1->CR1 |= I2C_CR1_START;

    if (!wait_sr1(I2C_SR1_SB))
    {
        abort_transfer();
        return DRV_I2C_TIMEOUT;
    }

    /* Writing DR after SB clears SB (EV5) and sends the address. */
    I2C1->DR = (uint32_t)(((uint32_t)addr7 << 1) | (uint32_t)dir);

    {
        const uint32_t t0 = drv_timer_now_us();

        for (;;)
        {
            const uint32_t sr1 = I2C1->SR1;

            if ((sr1 & I2C_SR1_ADDR) != 0U)
            {
                break;
            }

            if ((sr1 & I2C_SR1_AF) != 0U)
            {
                /* Nobody acknowledged the address: device absent or wrong
                 * address. This is the answer drv_i2c_probe() relies on.  */
                abort_transfer();
                return DRV_I2C_NACK;
            }

            if (drv_timer_is_expired(t0, I2C_TIMEOUT_US))
            {
                abort_transfer();
                return DRV_I2C_TIMEOUT;
            }
        }
    }

    return DRV_I2C_OK;
}

/** @brief ADDR is cleared by reading SR1 then SR2, in that order. */
static void clear_addr(void)
{
    (void)I2C1->SR1;
    (void)I2C1->SR2;
}

static drv_i2c_status_t send_bytes(const uint8_t *data, uint16_t len)
{
    uint16_t i;

    for (i = 0U; i < len; i++)
    {
        if (!wait_sr1(I2C_SR1_TXE))
        {
            abort_transfer();
            return DRV_I2C_TIMEOUT;
        }

        if ((I2C1->SR1 & I2C_SR1_AF) != 0U)
        {
            abort_transfer();
            return DRV_I2C_NACK;
        }

        I2C1->DR = (uint32_t)data[i];
    }

    return DRV_I2C_OK;
}

/** @brief Wait for the last byte to leave, then release the bus. */
static drv_i2c_status_t end_write(void)
{
    drv_i2c_status_t st = DRV_I2C_OK;

    /* BTF, not TXE: TXE only means DR is empty, the byte may still be in
     * the shift register. Issuing STOP then would cut it off.            */
    if (!wait_sr1(I2C_SR1_BTF))
    {
        st = DRV_I2C_TIMEOUT;
    }

    I2C1->CR1 |= I2C_CR1_STOP;

    return st;
}

/* ------------------------------------------------------------------------- */
/* Public API                                                                 */
/* ------------------------------------------------------------------------- */

void drv_i2c_init(void)
{
    RCC->AHB1ENR |= RCC_AHB1ENR_GPIOBEN;
    RCC->APB1ENR |= RCC_APB1ENR_I2C1EN;

    bus_recover();

    /* Open drain is mandatory: I2C devices only ever pull a line low and let
     * the pull-up raise it. A push-pull output driving high while a slave
     * pulls low is a short circuit.                                      */
    GPIOB->OTYPER  |= ((uint32_t)1U << PIN_SCL) | ((uint32_t)1U << PIN_SDA);
    GPIOB->OSPEEDR &= ~((FIELD_2BIT_MASK << (PIN_SCL * 2U)) | (FIELD_2BIT_MASK << (PIN_SDA * 2U)));
    GPIOB->OSPEEDR |=  ((SPEED_HIGH << (PIN_SCL * 2U)) | (SPEED_HIGH << (PIN_SDA * 2U)));

    /* Internal pull-ups (~40 kOhm) are only a backstop; the OLED module
     * carries proper 4.7 kOhm resistors that set the real rise time.     */
    GPIOB->PUPDR &= ~((FIELD_2BIT_MASK << (PIN_SCL * 2U)) | (FIELD_2BIT_MASK << (PIN_SDA * 2U)));
    GPIOB->PUPDR |=  ((PUPD_PULLUP << (PIN_SCL * 2U)) | (PUPD_PULLUP << (PIN_SDA * 2U)));

    /* PB8 and PB9 are pins 8..15, so they live in AFR[1] (AFRH). */
    GPIOB->AFR[1] &= ~((FIELD_4BIT_MASK << ((PIN_SCL - 8U) * 4U)) | (FIELD_4BIT_MASK << ((PIN_SDA - 8U) * 4U)));
    GPIOB->AFR[1] |=  ((I2C_AF4 << ((PIN_SCL - 8U) * 4U)) | (I2C_AF4 << ((PIN_SDA - 8U) * 4U)));

    pin_mode(PIN_SCL, MODE_ALTERNATE);
    pin_mode(PIN_SDA, MODE_ALTERNATE);

    /* Software reset clears a BUSY flag latched while the pins were GPIO. */
    I2C1->CR1 = I2C_CR1_SWRST;
    I2C1->CR1 = 0U;

    I2C1->CR2   = I2C_FREQ_MHZ;                   /* PCLK1 in MHz          */
    I2C1->CCR   = I2C_CCR_FS | I2C_CCR_400K;      /* fast mode, DUTY = 0   */
    I2C1->TRISE = I2C_TRISE_400K;

    I2C1->CR1 |= I2C_CR1_PE;
}

bool drv_i2c_probe(uint8_t addr7)
{
    bool found = false;

    if (begin(addr7, DIR_WRITE) == DRV_I2C_OK)
    {
        clear_addr();
        I2C1->CR1 |= I2C_CR1_STOP;
        found = true;
    }

    return found;
}

drv_i2c_status_t drv_i2c_write_prefixed(uint8_t addr7, uint8_t prefix,
                                        const uint8_t *data, uint16_t len)
{
    drv_i2c_status_t st;

    if ((data == NULL) && (len > 0U))
    {
        return DRV_I2C_PARAM;
    }

    st = begin(addr7, DIR_WRITE);

    if (st == DRV_I2C_OK)
    {
        clear_addr();
        st = send_bytes(&prefix, 1U);
    }

    if ((st == DRV_I2C_OK) && (len > 0U))
    {
        st = send_bytes(data, len);
    }

    if (st == DRV_I2C_OK)
    {
        st = end_write();
    }

    return st;
}

drv_i2c_status_t drv_i2c_write(uint8_t addr7, const uint8_t *data, uint16_t len)
{
    drv_i2c_status_t st;

    if ((data == NULL) || (len == 0U))
    {
        return DRV_I2C_PARAM;
    }

    st = begin(addr7, DIR_WRITE);

    if (st == DRV_I2C_OK)
    {
        clear_addr();
        st = send_bytes(data, len);
    }

    if (st == DRV_I2C_OK)
    {
        st = end_write();
    }

    return st;
}

drv_i2c_status_t drv_i2c_read(uint8_t addr7, uint8_t *data, uint16_t len)
{
    drv_i2c_status_t st;

    if ((data == NULL) || (len == 0U))
    {
        return DRV_I2C_PARAM;
    }

    if (len == 1U)
    {
        /* Single byte: NACK must already be armed when ADDR is cleared,
         * because reception of the only byte begins immediately after.   */
        I2C1->CR1 &= ~(I2C_CR1_ACK | I2C_CR1_POS);
        st = begin(addr7, DIR_READ);

        if (st == DRV_I2C_OK)
        {
            /* Interrupts are masked for these two register accesses only:
             * an ISR landing between them could let the byte complete
             * before STOP is armed, and the slave would start another.   */
            __disable_irq();
            clear_addr();
            I2C1->CR1 |= I2C_CR1_STOP;
            __enable_irq();

            if (wait_sr1(I2C_SR1_RXNE))
            {
                data[0] = (uint8_t)I2C1->DR;
            }
            else
            {
                st = DRV_I2C_TIMEOUT;
            }
        }
    }
    else if (len == 2U)
    {
        /* Two bytes: POS moves the NACK onto the byte AFTER the one being
         * received, which is the only way to NACK the second byte in time. */
        I2C1->CR1 |= I2C_CR1_ACK | I2C_CR1_POS;
        st = begin(addr7, DIR_READ);

        if (st == DRV_I2C_OK)
        {
            __disable_irq();
            clear_addr();
            I2C1->CR1 &= ~I2C_CR1_ACK;
            __enable_irq();

            if (wait_sr1(I2C_SR1_BTF))
            {
                I2C1->CR1 |= I2C_CR1_STOP;
                data[0] = (uint8_t)I2C1->DR;
                data[1] = (uint8_t)I2C1->DR;
            }
            else
            {
                abort_transfer();
                st = DRV_I2C_TIMEOUT;
            }
        }

        I2C1->CR1 &= ~I2C_CR1_POS;
    }
    else
    {
        uint16_t i = 0U;

        I2C1->CR1 &= ~I2C_CR1_POS;
        I2C1->CR1 |= I2C_CR1_ACK;
        st = begin(addr7, DIR_READ);

        if (st == DRV_I2C_OK)
        {
            clear_addr();

            /* Ordinary bytes, acknowledged, until three remain. */
            while ((st == DRV_I2C_OK) && ((uint16_t)(len - i) > 3U))
            {
                if (wait_sr1(I2C_SR1_RXNE))
                {
                    data[i] = (uint8_t)I2C1->DR;
                    i++;
                }
                else
                {
                    st = DRV_I2C_TIMEOUT;
                }
            }

            /* Last three bytes, RM0383 method: waiting for BTF means both
             * DR and the shift register are full and SCL is stretched, so
             * the ACK and STOP changes below are never in a race with the
             * wire, however late an interrupt makes them.               */
            if ((st == DRV_I2C_OK) && wait_sr1(I2C_SR1_BTF))
            {
                I2C1->CR1 &= ~I2C_CR1_ACK;          /* NACK the last byte */
                data[i] = (uint8_t)I2C1->DR;        /* N-2                */
                i++;

                if (wait_sr1(I2C_SR1_BTF))
                {
                    I2C1->CR1 |= I2C_CR1_STOP;
                    data[i] = (uint8_t)I2C1->DR;    /* N-1                */
                    i++;

                    if (wait_sr1(I2C_SR1_RXNE))
                    {
                        data[i] = (uint8_t)I2C1->DR; /* N                 */
                    }
                    else
                    {
                        st = DRV_I2C_TIMEOUT;
                    }
                }
                else
                {
                    st = DRV_I2C_TIMEOUT;
                }
            }
            else
            {
                st = DRV_I2C_TIMEOUT;
            }

            if (st != DRV_I2C_OK)
            {
                abort_transfer();
            }
        }
    }

    return st;
}
