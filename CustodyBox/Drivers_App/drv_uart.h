/**
 * @file    drv_uart.h
 * @brief   Interrupt-driven USART2 driver (115200 8N1) over the ST-Link VCP.
 *
 * The course forbids polling. Transmission is queued into a ring buffer and
 * drained by the TXE interrupt, so drv_uart_write() returns immediately and
 * the main loop never waits for the wire. That matters here: the loop has to
 * stay responsive for knock detection while a log line is still going out.
 */

#ifndef DRV_UART_H
#define DRV_UART_H

#include <stdint.h>
#include <stdbool.h>

/**
 * @brief Configure PA2/PA3, USART2 and its NVIC channel.
 * @note  Must be called once, before any other drv_uart function.
 */
void drv_uart_init(void);

/**
 * @brief Queue one byte for transmission.
 * @return false if the transmit buffer is full (the byte is discarded).
 */
bool drv_uart_write_byte(uint8_t data);

/**
 * @brief Queue a null-terminated string for transmission.
 * @return false if the string did not fit entirely in the transmit buffer.
 */
bool drv_uart_write(const char *text);

/**
 * @brief Queue an unsigned value rendered as decimal digits.
 * @note  Used by the calibration dump, where raw ADC values and timestamps
 *        have to reach the PC as readable numbers.
 */
bool drv_uart_write_u32(uint32_t value);

/**
 * @brief Fetch one received byte, if any.
 * @param data  destination, written only when the function returns true.
 * @return true when a byte was available.
 */
bool drv_uart_read_byte(uint8_t *data);

/** @brief true while bytes are still waiting in the transmit buffer. */
bool drv_uart_tx_busy(void);

#endif /* DRV_UART_H */
