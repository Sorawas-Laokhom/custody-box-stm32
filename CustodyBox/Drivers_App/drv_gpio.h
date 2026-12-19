/**
 * @file    drv_gpio.h
 * @brief   GPIO driver for Knock Pattern Lock (STM32F411RE + Training Shield 1)
 *
 * DRIVER LAYER.
 * The Application layer must never see a port name, a pin number or a register.
 * It only uses the logical identifiers declared below (LED_RED, BTN_ENROLL, ...).
 * If the hardware changes, only drv_gpio.c is edited; the application is untouched.
 */

#ifndef DRV_GPIO_H
#define DRV_GPIO_H

#include <stdint.h>
#include <stdbool.h>

/** Logical LED identifiers. Physical mapping lives in drv_gpio.c. */
typedef enum
{
    LED_BLUE   = 0,   /* knock hit / heartbeat            */
    LED_RED    = 1,   /* LOCKED / DENIED / LOCKOUT        */
    LED_YELLOW = 2,   /* LISTENING / ENROLL               */
    LED_GREEN  = 3,   /* UNLOCKED                         */
    LED_COUNT  = 4
} drv_gpio_led_t;

/** Logical button identifiers. Physical mapping lives in drv_gpio.c. */
typedef enum
{
    BTN_ENROLL = 0,   /* enter enrollment mode (long press) */
    BTN_CANCEL = 1,   /* abort current operation           */
    BTN_LOCK   = 2,   /* force re-lock immediately         */
    BTN_CALIB  = 3,   /* dump raw data over UART           */
    BTN_COUNT  = 4
} drv_gpio_btn_t;

/** Value written to the 7-segment BCD decoder to blank the display. */
#define DRV_GPIO_SEG_BLANK  ((uint8_t)0x0FU)

/**
 * @brief Configure every on-board pin used by the project.
 * @note  Must be called once, before any other drv_gpio function.
 */
void drv_gpio_init(void);

/**
 * @brief Drive one LED.
 * @param led  logical LED identifier
 * @param on   true = light up, false = turn off
 */
void drv_gpio_led_write(drv_gpio_led_t led, bool on);

/** @brief Invert the current state of one LED. */
void drv_gpio_led_toggle(drv_gpio_led_t led);

/** @brief Turn every LED off in a single call. */
void drv_gpio_led_all_off(void);

/**
 * @brief Read the raw (not debounced) level of one button.
 * @return true while the button is physically held down.
 * @note  Debouncing is an Application-layer decision, not a driver duty.
 */
bool drv_gpio_button_is_pressed(drv_gpio_btn_t btn);

/**
 * @brief Show one digit on the 7-segment display.
 * @param value  0..9 to display a digit, DRV_GPIO_SEG_BLANK to blank it.
 */
void drv_gpio_seg_write(uint8_t value);

#endif /* DRV_GPIO_H */
