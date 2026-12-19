/**
 * @file    drv_exti.c
 * @brief   Register-level EXTI driver (CMSIS only, no HAL).
 *
 * Buttons, all active low with a pull-up:
 *   PA10 ENROLL  -> EXTI line 10 -> EXTI15_10_IRQHandler
 *   PB3  CANCEL  -> EXTI line 3  -> EXTI3_IRQHandler
 *   PB5  RESEAL  -> EXTI line 5  -> EXTI9_5_IRQHandler
 *   PB4  CALIB   -> EXTI line 4  -> EXTI4_IRQHandler
 *
 * Note on line numbering: an EXTI line belongs to a pin NUMBER, not a port.
 * Line 10 can listen to PA10 or PB10 but never both. This project uses PB10
 * for a 7-segment output, which needs no interrupt, so line 10 is free for
 * PA10. The same applies to line 3 (PB3 button versus PA3 UART RX).
 *
 * The pin numbers below must stay in sync with the tables in drv_gpio.c.
 * They are duplicated here on purpose: SYSCFG needs the port encoding, which
 * is an EXTI concern that does not belong in the GPIO driver's API.
 */

#include "drv_exti.h"
#include "drv_timer.h"
#include "stm32f4xx.h"
#include <stddef.h>   /* NULL */

/* ------------------------------------------------------------------------- */
/* Configuration                                                              */
/* ------------------------------------------------------------------------- */

#define LINE_ENROLL     ((uint32_t)10U)
#define LINE_CANCEL     ((uint32_t)3U)
#define LINE_RESEAL     ((uint32_t)5U)
#define LINE_CALIB      ((uint32_t)4U)

/* SYSCFG_EXTICR port encoding: 0 = port A, 1 = port B, 2 = port C. */
#define PORT_A          ((uint32_t)0U)
#define PORT_B          ((uint32_t)1U)

/* Mechanical contacts bounce for a few milliseconds. Edges closer together
 * than this are the same physical press and are discarded.                 */
#define DEBOUNCE_US     ((uint32_t)30000U)

/* A press on CANCEL / CALIB / RESEAL only counts if the pin is STILL low
 * this long after the falling edge. A real press lasts 100 ms or more; a
 * spike induced on the wire (the servo motor switching on, a relay) lasts
 * microseconds and is gone by then. Without this check, the servo closing
 * the latch could fire a phantom CANCEL on the same bench wiring.        */
#define CONFIRM_US      ((uint32_t)20000U)

/* How long ENROLL must be held to mean "enter enrollment mode". */
#define LONG_PRESS_US   ((uint32_t)3000000U)

/* Power-of-two queue so the wrap is a mask, not a modulo. */
#define EVT_QUEUE_SIZE  ((uint8_t)8U)
#define EVT_QUEUE_MASK  ((uint8_t)(EVT_QUEUE_SIZE - 1U))

/* ------------------------------------------------------------------------- */
/* Shared state                                                               */
/* ------------------------------------------------------------------------- */

static volatile drv_exti_event_t evt_queue[EVT_QUEUE_SIZE];
static volatile uint8_t          evt_head = 0U;   /* producer: ISR       */
static volatile uint8_t          evt_tail = 0U;   /* consumer: main loop */

/* Debounce reference per line, indexed by the helper below. */
static volatile uint32_t last_edge_us[4] = { 0U, 0U, 0U, 0U };

#define IDX_ENROLL  ((uint8_t)0U)
#define IDX_CANCEL  ((uint8_t)1U)
#define IDX_RESEAL  ((uint8_t)2U)
#define IDX_CALIB   ((uint8_t)3U)

/* Simple buttons: an accepted edge waits here until the main loop has
 * confirmed the level, see CONFIRM_US.                                   */
static volatile bool     press_pending[4]  = { false, false, false, false };
static volatile uint32_t press_edge_us[4]  = { 0U, 0U, 0U, 0U };

/* ENROLL needs state because its meaning depends on how long it is held. */
static volatile bool     enroll_down      = false;
static volatile uint32_t enroll_down_us   = 0U;
static volatile bool     enroll_long_sent = false;

/* ------------------------------------------------------------------------- */
/* Private helpers                                                            */
/* ------------------------------------------------------------------------- */

/** @brief Push an event, dropping it if the queue is full. */
static void evt_push(drv_exti_event_t event)
{
    const uint8_t next = (uint8_t)((evt_head + 1U) & EVT_QUEUE_MASK);

    if (next != evt_tail)
    {
        evt_queue[evt_head] = event;
        evt_head = next;
    }
    /* Queue full: the event is dropped rather than overwriting an older one
     * that the FSM has not consumed yet.                                   */
}

/**
 * @brief Debounce filter shared by every line.
 * @return true when this edge should be treated as real.
 */
static bool edge_accepted(uint8_t idx)
{
    const uint32_t now     = drv_timer_now_us();
    bool           accept  = false;

    if ((uint32_t)(now - last_edge_us[idx]) >= DEBOUNCE_US)
    {
        last_edge_us[idx] = now;
        accept = true;
    }

    return accept;
}

/** @brief Route one EXTI line to a port and enable both edges on it. */
static void exti_line_config(uint32_t line, uint32_t port_code, bool both_edges)
{
    const uint32_t reg   = line / 4U;         /* EXTICR[0..3] covers 4 lines */
    const uint32_t shift = (line % 4U) * 4U;  /* 4 bits per line             */

    SYSCFG->EXTICR[reg] &= ~((uint32_t)0x0FU << shift);
    SYSCFG->EXTICR[reg] |= (port_code << shift);

    /* Falling edge = the moment the button is pressed (active low). */
    EXTI->FTSR |= ((uint32_t)1U << line);

    if (both_edges)
    {
        /* Rising edge = release. Only ENROLL needs it, to measure hold time. */
        EXTI->RTSR |= ((uint32_t)1U << line);
    }
    else
    {
        EXTI->RTSR &= ~((uint32_t)1U << line);
    }

    /* IMR unmasks the line so it can reach the NVIC. A line configured but
     * left masked produces nothing, with no error anywhere.               */
    EXTI->IMR |= ((uint32_t)1U << line);
}

/* ------------------------------------------------------------------------- */
/* Public API                                                                 */
/* ------------------------------------------------------------------------- */

void drv_exti_init(void)
{
    /* SYSCFG owns the EXTICR registers that select the port. Forgetting this
     * clock is the classic EXTI bug: the code looks right and nothing fires. */
    RCC->APB2ENR |= RCC_APB2ENR_SYSCFGEN;

    exti_line_config(LINE_ENROLL, PORT_A, true);   /* needs release edge */
    exti_line_config(LINE_CANCEL, PORT_B, false);
    exti_line_config(LINE_RESEAL, PORT_B, false);
    exti_line_config(LINE_CALIB,  PORT_B, false);

    /* Clear anything latched while configuring. PR is cleared by writing 1. */
    EXTI->PR = ((uint32_t)1U << LINE_ENROLL)
             | ((uint32_t)1U << LINE_CANCEL)
             | ((uint32_t)1U << LINE_RESEAL)
             | ((uint32_t)1U << LINE_CALIB);

    NVIC_EnableIRQ(EXTI3_IRQn);
    NVIC_EnableIRQ(EXTI4_IRQn);
    NVIC_EnableIRQ(EXTI9_5_IRQn);
    NVIC_EnableIRQ(EXTI15_10_IRQn);
}

/** @brief Confirm one pending simple-button press by its pin level. */
static void confirm_press(uint8_t idx, uint32_t pin, drv_exti_event_t event)
{
    if (press_pending[idx]
        && (drv_timer_elapsed_us(press_edge_us[idx]) >= CONFIRM_US))
    {
        press_pending[idx] = false;

        /* Active low: still low means a finger, not a spike. */
        if ((GPIOB->IDR & ((uint32_t)1U << pin)) == 0U)
        {
            evt_push(event);
        }
    }
}

void drv_exti_task(void)
{
    /* All three simple buttons are on port B. */
    confirm_press(IDX_CANCEL, LINE_CANCEL, BTN_EVT_CANCEL);
    confirm_press(IDX_CALIB,  LINE_CALIB,  BTN_EVT_CALIB);
    confirm_press(IDX_RESEAL, LINE_RESEAL, BTN_EVT_RESEAL);

    /* Holding a button generates no edge, so the ISR cannot notice that the
     * long-press threshold has been crossed. The main loop does it here, and
     * the event fires the instant 3 s elapse rather than on release.       */
    if (enroll_down && !enroll_long_sent)
    {
        if (drv_timer_elapsed_us(enroll_down_us) >= LONG_PRESS_US)
        {
            enroll_long_sent = true;
            evt_push(BTN_EVT_ENROLL_LONG);
        }
    }
}

bool drv_exti_get_event(drv_exti_event_t *event)
{
    bool available = false;

    if ((event != NULL) && (evt_tail != evt_head))
    {
        *event   = evt_queue[evt_tail];
        evt_tail = (uint8_t)((evt_tail + 1U) & EVT_QUEUE_MASK);
        available = true;
    }

    return available;
}

/* ------------------------------------------------------------------------- */
/* Interrupt Service Routines                                                 */
/* ------------------------------------------------------------------------- */

/**
 * @brief Common handling for the three simple buttons.
 *
 * The pending flag is cleared first, before the debounce test. Clearing it
 * only for accepted edges would leave the flag set on a bounce, and the NVIC
 * would re-enter this handler forever.
 */
static void simple_button_isr(uint32_t line, uint8_t idx)
{
    EXTI->PR = ((uint32_t)1U << line);

    /* The ISR only notes the edge; drv_exti_task() turns it into an event
     * once the level has been confirmed, so the ISR never waits.       */
    if (edge_accepted(idx))
    {
        press_edge_us[idx] = drv_timer_now_us();
        press_pending[idx] = true;
    }
}

void EXTI3_IRQHandler(void)
{
    if ((EXTI->PR & ((uint32_t)1U << LINE_CANCEL)) != 0U)
    {
        simple_button_isr(LINE_CANCEL, IDX_CANCEL);
    }
}

void EXTI4_IRQHandler(void)
{
    if ((EXTI->PR & ((uint32_t)1U << LINE_CALIB)) != 0U)
    {
        simple_button_isr(LINE_CALIB, IDX_CALIB);
    }
}

/**
 * @brief Lines 5 to 9 share one NVIC channel.
 *
 * PR must be inspected to find which line actually fired, and only that bit
 * may be cleared. Clearing the whole register would swallow an event from a
 * different line that arrived in the same instant.
 */
void EXTI9_5_IRQHandler(void)
{
    if ((EXTI->PR & ((uint32_t)1U << LINE_RESEAL)) != 0U)
    {
        simple_button_isr(LINE_RESEAL, IDX_RESEAL);
    }
}

/**
 * @brief Lines 10 to 15 share one NVIC channel. Only ENROLL uses it here.
 *
 * Both edges are enabled, so the handler has to read the pin to tell a press
 * from a release. It records timing and never waits: the decision between a
 * short and a long press is made in drv_exti_task().
 */
void EXTI15_10_IRQHandler(void)
{
    if ((EXTI->PR & ((uint32_t)1U << LINE_ENROLL)) != 0U)
    {
        EXTI->PR = ((uint32_t)1U << LINE_ENROLL);

        if (edge_accepted(IDX_ENROLL))
        {
            /* Active low: a low level means the button is currently down. */
            const bool is_down = ((GPIOA->IDR & ((uint32_t)1U << LINE_ENROLL)) == 0U);

            if (is_down)
            {
                enroll_down      = true;
                enroll_down_us   = drv_timer_now_us();
                enroll_long_sent = false;
            }
            else
            {
                enroll_down = false;

                /* Released before the threshold, and the long event was never
                 * sent, so this was a tap.                                 */
                if (!enroll_long_sent)
                {
                    evt_push(BTN_EVT_ENROLL_SHORT);
                }
            }
        }
    }
}
