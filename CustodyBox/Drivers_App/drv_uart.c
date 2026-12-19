/**
 * @file    drv_uart.c
 * @brief   Register-level USART2 driver, interrupt driven (CMSIS only, no HAL).
 *
 * Wiring: PA2 = USART2_TX, PA3 = USART2_RX, both on alternate function 7.
 * Those two pins reach the ST-Link virtual COM port, so a plain USB cable is
 * the only hardware needed to read the log on a PC.
 *
 * Clock assumption: 16 MHz HSI, no PLL, APB1 prescaler 1.
 */

#include "drv_uart.h"
#include "stm32f4xx.h"
#include <stddef.h>   /* NULL */

/* ------------------------------------------------------------------------- */
/* Configuration                                                              */
/* ------------------------------------------------------------------------- */

#define UART_TX_PIN     ((uint32_t)2U)
#define UART_RX_PIN     ((uint32_t)3U)
#define UART_AF7        ((uint32_t)7U)

#define MODE_ALTERNATE  ((uint32_t)0x02U)
#define FIELD_2BIT_MASK ((uint32_t)0x03U)
#define FIELD_4BIT_MASK ((uint32_t)0x0FU)

/* USART_BRR = round(f_CLK / baud) = round(16000000 / 115200) = 139.
 * Real baud = 16000000 / 139 = 115108, an error of 0.08 %, well inside the
 * 2 % a UART receiver tolerates.                                           */
#define UART_BRR_115200 ((uint32_t)139U)

/* Ring buffer sizes must be powers of two so the wrap can use a mask instead
 * of a modulo, which keeps the ISR short and free of division.             */
#define TX_BUF_SIZE     ((uint16_t)1024U)   /* holds a full status report */
#define TX_BUF_MASK     ((uint16_t)(TX_BUF_SIZE - 1U))
#define RX_BUF_SIZE     ((uint16_t)64U)
#define RX_BUF_MASK     ((uint16_t)(RX_BUF_SIZE - 1U))

#define DECIMAL_DIGITS_MAX ((uint8_t)10U)   /* 4294967295 is 10 digits */

/* ------------------------------------------------------------------------- */
/* Shared state                                                               */
/* ------------------------------------------------------------------------- */

/* volatile is mandatory: each variable below is written by one context and
 * read by the other. Without it the optimiser may cache a stale copy in a
 * register and the buffer silently stops draining.                         */
static volatile uint8_t  tx_buf[TX_BUF_SIZE];
static volatile uint16_t tx_head = 0U;   /* producer: main loop */
static volatile uint16_t tx_tail = 0U;   /* consumer: ISR       */

static volatile uint8_t  rx_buf[RX_BUF_SIZE];
static volatile uint16_t rx_head = 0U;   /* producer: ISR       */
static volatile uint16_t rx_tail = 0U;   /* consumer: main loop */

/* ------------------------------------------------------------------------- */
/* Private helpers                                                            */
/* ------------------------------------------------------------------------- */

static void uart_gpio_init(void)
{
    RCC->AHB1ENR |= RCC_AHB1ENR_GPIOAEN;

    /* Alternate function mode hands the pin over to the USART peripheral. */
    GPIOA->MODER &= ~(FIELD_2BIT_MASK << (UART_TX_PIN * 2U));
    GPIOA->MODER |=  (MODE_ALTERNATE  << (UART_TX_PIN * 2U));
    GPIOA->MODER &= ~(FIELD_2BIT_MASK << (UART_RX_PIN * 2U));
    GPIOA->MODER |=  (MODE_ALTERNATE  << (UART_RX_PIN * 2U));

    /* AFRL covers pins 0-7, so both PA2 and PA3 use AFR[0]. Selecting AF7
     * routes these pins to USART2 rather than to TIM2 or SPI.             */
    GPIOA->AFR[0] &= ~(FIELD_4BIT_MASK << (UART_TX_PIN * 4U));
    GPIOA->AFR[0] |=  (UART_AF7        << (UART_TX_PIN * 4U));
    GPIOA->AFR[0] &= ~(FIELD_4BIT_MASK << (UART_RX_PIN * 4U));
    GPIOA->AFR[0] |=  (UART_AF7        << (UART_RX_PIN * 4U));
}

/* ------------------------------------------------------------------------- */
/* Public API                                                                 */
/* ------------------------------------------------------------------------- */

void drv_uart_init(void)
{
    uart_gpio_init();

    RCC->APB1ENR |= RCC_APB1ENR_USART2EN;

    /* Configure while the peripheral is disabled: several CR1 fields are
     * only guaranteed to latch correctly when UE is still 0.              */
    USART2->CR1 = 0U;
    USART2->CR2 = 0U;                 /* 1 stop bit                        */
    USART2->CR3 = 0U;                 /* no flow control, no DMA yet       */
    USART2->BRR = UART_BRR_115200;

    /* 8 data bits (M = 0), no parity (PCE = 0), transmitter and receiver on.
     * RXNEIE fires an interrupt on every byte received; TXEIE stays off and
     * is switched on only while the transmit buffer has work to do.       */
    USART2->CR1 |= USART_CR1_TE | USART_CR1_RE | USART_CR1_RXNEIE;

    NVIC_EnableIRQ(USART2_IRQn);

    USART2->CR1 |= USART_CR1_UE;      /* enable the peripheral last        */
}

bool drv_uart_write_byte(uint8_t data)
{
    const uint16_t next = (uint16_t)((tx_head + 1U) & TX_BUF_MASK);
    bool           ok   = false;

    /* next == tail means the buffer is full. One slot is deliberately left
     * unused so that "head == tail" can mean empty and nothing else.      */
    if (next != tx_tail)
    {
        tx_buf[tx_head] = data;
        tx_head = next;

        /* Enabling TXEIE is what starts transmission: TXE is already set on
         * an idle USART, so the interrupt fires as soon as it is unmasked. */
        USART2->CR1 |= USART_CR1_TXEIE;
        ok = true;
    }

    return ok;
}

bool drv_uart_write(const char *text)
{
    bool ok = true;

    if (text != NULL)
    {
        uint32_t i = 0U;

        while ((text[i] != '\0') && ok)
        {
            ok = drv_uart_write_byte((uint8_t)text[i]);
            i++;
        }
    }
    else
    {
        ok = false;
    }

    return ok;
}

bool drv_uart_write_u32(uint32_t value)
{
    char     digits[DECIMAL_DIGITS_MAX];
    uint32_t remaining = value;
    uint8_t  count     = 0U;
    bool     ok        = true;

    /* Digits come out least significant first, so they are buffered and then
     * emitted in reverse. No division library call, no sprintf.           */
    do
    {
        digits[count] = (char)('0' + (char)(remaining % 10U));
        remaining /= 10U;
        count++;
    } while ((remaining > 0U) && (count < DECIMAL_DIGITS_MAX));

    while ((count > 0U) && ok)
    {
        count--;
        ok = drv_uart_write_byte((uint8_t)digits[count]);
    }

    return ok;
}

bool drv_uart_read_byte(uint8_t *data)
{
    bool available = false;

    if ((data != NULL) && (rx_tail != rx_head))
    {
        *data   = rx_buf[rx_tail];
        rx_tail = (uint16_t)((rx_tail + 1U) & RX_BUF_MASK);
        available = true;
    }

    return available;
}

bool drv_uart_tx_busy(void)
{
    return (tx_head != tx_tail);
}

/* ------------------------------------------------------------------------- */
/* Interrupt Service Routine                                                  */
/* ------------------------------------------------------------------------- */

/**
 * @brief USART2 interrupt handler.
 *
 * The name must match the vector table entry in startup_stm32f411retx.s
 * exactly, otherwise the weak default handler runs and the CPU ends up in an
 * infinite loop. The ISR only moves bytes between the peripheral and the ring
 * buffers; parsing of admin commands happens in the main loop.
 */
void USART2_IRQHandler(void)
{
    const uint32_t status = USART2->SR;

    /* --- Reception ------------------------------------------------------ */
    if ((status & USART_SR_RXNE) != 0U)
    {
        /* Reading DR clears RXNE automatically; no manual flag clear needed. */
        const uint8_t  data = (uint8_t)USART2->DR;
        const uint16_t next = (uint16_t)((rx_head + 1U) & RX_BUF_MASK);

        if (next != rx_tail)
        {
            rx_buf[rx_head] = data;
            rx_head = next;
        }
        /* Buffer full: the byte is dropped on purpose. Overwriting older
         * data would corrupt a command already waiting to be parsed.      */
    }

    /* --- Overrun recovery ----------------------------------------------- */
    if ((status & USART_SR_ORE) != 0U)
    {
        /* ORE is set when a byte arrived before the previous one was read.
         * It is cleared by a read of SR followed by a read of DR; SR was
         * read at the top of this function, so reading DR completes it.
         * Left uncleared, ORE blocks every further RXNE interrupt.        */
        (void)USART2->DR;
    }

    /* --- Transmission --------------------------------------------------- */
    if (((status & USART_SR_TXE) != 0U) && ((USART2->CR1 & USART_CR1_TXEIE) != 0U))
    {
        if (tx_tail == tx_head)
        {
            /* Nothing left to send. TXEIE must be masked here, otherwise
             * TXE stays high and the interrupt would re-enter forever.    */
            USART2->CR1 &= ~USART_CR1_TXEIE;
        }
        else
        {
            /* Writing DR clears TXE and starts shifting the byte out.     */
            USART2->DR = tx_buf[tx_tail];
            tx_tail = (uint16_t)((tx_tail + 1U) & TX_BUF_MASK);
        }
    }
}
