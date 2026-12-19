/**
 * @file    drv_gpio.c
 * @brief   Register-level GPIO driver (CMSIS only, no HAL).
 *
 * Pin map (Training Shield 1 Rev 02.00, verified on the physical board):
 *   LED blue   D13 / PA5      LED red    D12 / PA6
 *   LED yellow D11 / PA7      LED green  D10 / PB6
 *   BTN enroll D2  / PA10     BTN cancel D3  / PB3
 *   BTN lock   D4  / PB5      BTN calib  D5  / PB4
 *   7-seg BCD  bit0 D9/PC7, bit1 D7/PA8, bit2 D6/PB10, bit3 D8/PA9
 */

#include "drv_gpio.h"
#include "stm32f4xx.h"

/* ------------------------------------------------------------------------- */
/* Local types and constants                                                  */
/* ------------------------------------------------------------------------- */

/** One physical pin = a port base address plus a bit position. */
typedef struct
{
    GPIO_TypeDef *port;
    uint32_t      pin;
} gpio_pin_t;

/* MODER field values (RM0383 section 8.4.1) */
#define MODE_INPUT      ((uint32_t)0x00U)
#define MODE_OUTPUT     ((uint32_t)0x01U)

/* PUPDR field values (RM0383 section 8.4.4) */
#define PUPD_NONE       ((uint32_t)0x00U)
#define PUPD_PULLUP     ((uint32_t)0x01U)

/* Two-bit fields occupy bits (2*pin) and (2*pin + 1) */
#define FIELD_2BIT_MASK ((uint32_t)0x03U)

#define SEG_BCD_BITS    ((uint8_t)4U)

/* ------------------------------------------------------------------------- */
/* Pin tables: the ONLY place where physical wiring is described              */
/* ------------------------------------------------------------------------- */

static const gpio_pin_t led_map[LED_COUNT] =
{
    { GPIOA, 5U  },   /* LED_BLUE   */
    { GPIOA, 6U  },   /* LED_RED    */
    { GPIOA, 7U  },   /* LED_YELLOW */
    { GPIOB, 6U  }    /* LED_GREEN  */
};

static const gpio_pin_t btn_map[BTN_COUNT] =
{
    { GPIOA, 10U },   /* BTN_ENROLL */
    { GPIOB, 3U  },   /* BTN_CANCEL */
    { GPIOB, 5U  },   /* BTN_LOCK   */
    { GPIOB, 4U  }    /* BTN_CALIB  */
};

/* Index 0 = LSB (2^0) ... index 3 = MSB (2^3) of the BCD decoder input. */
static const gpio_pin_t seg_map[SEG_BCD_BITS] =
{
    { GPIOC, 7U  },   /* 2^0 : D9 / PC7  */
    { GPIOA, 8U  },   /* 2^1 : D7 / PA8  */
    { GPIOB, 10U },   /* 2^2 : D6 / PB10 */
    { GPIOA, 9U  }    /* 2^3 : D8 / PA9  */
};

/* ------------------------------------------------------------------------- */
/* Private helpers                                                            */
/* ------------------------------------------------------------------------- */

/**
 * @brief Write a 2-bit field of a GPIO configuration register.
 *
 * Clear-then-set is mandatory. A bare OR can only turn bits on, so a field
 * left at its reset value of 0b11 (analog mode) could never be changed.
 */
static void gpio_write_2bit_field(volatile uint32_t *reg, uint32_t pin, uint32_t value)
{
    const uint32_t shift = pin * 2U;

    *reg &= ~(FIELD_2BIT_MASK << shift);
    *reg |= (value << shift);
}

/** @brief Configure one pin as a push-pull, low-speed output. */
static void gpio_config_output(const gpio_pin_t *p)
{
    gpio_write_2bit_field(&p->port->MODER,   p->pin, MODE_OUTPUT);
    gpio_write_2bit_field(&p->port->OSPEEDR, p->pin, 0U);          /* low speed  */
    gpio_write_2bit_field(&p->port->PUPDR,   p->pin, PUPD_NONE);
    p->port->OTYPER &= ~((uint32_t)1U << p->pin);                  /* push-pull  */
}

/** @brief Configure one pin as an input with the internal pull-up enabled. */
static void gpio_config_input_pullup(const gpio_pin_t *p)
{
    gpio_write_2bit_field(&p->port->MODER, p->pin, MODE_INPUT);
    gpio_write_2bit_field(&p->port->PUPDR, p->pin, PUPD_PULLUP);
}

/** @brief Atomically set or clear one output pin through BSRR. */
static void gpio_write_pin(const gpio_pin_t *p, bool level)
{
    if (level)
    {
        p->port->BSRR = (uint32_t)1U << p->pin;          /* lower half = set   */
    }
    else
    {
        p->port->BSRR = (uint32_t)1U << (p->pin + 16U);  /* upper half = reset */
    }
}

/* ------------------------------------------------------------------------- */
/* Public API                                                                 */
/* ------------------------------------------------------------------------- */

void drv_gpio_init(void)
{
    uint32_t i;

    /* Enable the peripheral clock of every port used. A GPIO port with its
     * clock gated off ignores all register writes silently.               */
    RCC->AHB1ENR |= RCC_AHB1ENR_GPIOAEN | RCC_AHB1ENR_GPIOBEN | RCC_AHB1ENR_GPIOCEN;

    for (i = 0U; i < (uint32_t)LED_COUNT; i++)
    {
        gpio_config_output(&led_map[i]);
        gpio_write_pin(&led_map[i], false);
    }

    /* PB3 and PB4 leave reset in JTAG alternate-function mode (JTDO and
     * NJTRST). Writing MODER to input here releases them for GPIO use.
     * SWD debugging keeps working because it only needs PA13 and PA14.   */
    for (i = 0U; i < (uint32_t)BTN_COUNT; i++)
    {
        gpio_config_input_pullup(&btn_map[i]);
    }

    for (i = 0U; i < (uint32_t)SEG_BCD_BITS; i++)
    {
        gpio_config_output(&seg_map[i]);
    }

    drv_gpio_seg_write(DRV_GPIO_SEG_BLANK);
}

void drv_gpio_led_write(drv_gpio_led_t led, bool on)
{
    if (led < LED_COUNT)
    {
        gpio_write_pin(&led_map[led], on);
    }
}

void drv_gpio_led_toggle(drv_gpio_led_t led)
{
    if (led < LED_COUNT)
    {
        const gpio_pin_t *p = &led_map[led];

        /* ODR reads back the current output level; XOR flips just this bit. */
        p->port->ODR ^= ((uint32_t)1U << p->pin);
    }
}

void drv_gpio_led_all_off(void)
{
    uint32_t i;

    for (i = 0U; i < (uint32_t)LED_COUNT; i++)
    {
        gpio_write_pin(&led_map[i], false);
    }
}

bool drv_gpio_button_is_pressed(drv_gpio_btn_t btn)
{
    bool pressed = false;

    if (btn < BTN_COUNT)
    {
        const gpio_pin_t *p = &btn_map[btn];
        const uint32_t    level = p->port->IDR & ((uint32_t)1U << p->pin);

        /* Pull-up wiring: the pin idles high and is driven low when pressed. */
        pressed = (level == 0U);
    }

    return pressed;
}

void drv_gpio_seg_write(uint8_t value)
{
    uint32_t i;

    for (i = 0U; i < (uint32_t)SEG_BCD_BITS; i++)
    {
        const bool bit_set = ((value >> i) & 0x01U) != 0U;

        gpio_write_pin(&seg_map[i], bit_set);
    }
}
