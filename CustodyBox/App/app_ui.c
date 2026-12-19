/**
 * @file    app_ui.c
 * @brief   LED and 7-segment rendering of the lock state.
 *
 * LED meaning, chosen so the state is readable across a room without text:
 *
 *   red    solid       locked and waiting
 *   red    fast blink  locked out
 *   yellow solid       listening to a rhythm
 *   yellow slow blink  enrollment, first pass
 *   yellow fast blink  enrollment, confirmation pass
 *   green  solid       unlocked, relock countdown running
 *   green  slow blink  unlocked, lid open: countdown held
 *   green + yellow     choosing the item type; the digit is its number
 *   green + yellow     also WELCOME: no key yet, hold ENROLL
 *   blue   pulse       one flash per knock, slow heartbeat when idle
 *
 * While locked and idle, the red LED also shows the threat level:
 *   solid = CALM, slow blink = ALERT, fast blink = BREACH
 *
 * The blue heartbeat is the most useful of these during development: if a
 * knock produces no flash, the problem is in detection, not in the FSM. That
 * splits the search space in half before any debugging starts.
 */

#include "app_ui.h"
#include "drv_gpio.h"
#include "drv_timer.h"

#define BLINK_SLOW_US     ((uint32_t)500000U)
#define BLINK_FAST_US     ((uint32_t)150000U)
#define HEARTBEAT_US      ((uint32_t)1500000U)
#define HEARTBEAT_ON_US   ((uint32_t)60000U)
#define KNOCK_FLASH_US    ((uint32_t)60000U)
#define RESULT_HOLD_US    ((uint32_t)1200000U)

static fsm_state_t current      = FSM_IDLE_LOCKED;
static uint32_t    blink_ref    = 0U;
static bool        blink_on     = false;
static uint32_t    flash_until  = 0U;
static bool        flash_active = false;
static uint32_t    result_until = 0U;
static bool        result_shown = false;
static uint8_t     knock_digit  = 0U;
static threat_level_t threat     = THREAT_CALM;
static uint32_t    red_ref      = 0U;   /* threat blink, separate from the heartbeat */
static bool        red_on       = true;

/** @brief Wrap-safe "has this deadline passed" test. */
static bool passed(uint32_t now_us, uint32_t deadline_us)
{
    return ((uint32_t)(now_us - deadline_us) < 0x80000000U);
}

void app_ui_init(void)
{
    drv_gpio_led_all_off();
    drv_gpio_seg_write(DRV_GPIO_SEG_BLANK);

    current      = FSM_IDLE_LOCKED;
    blink_ref    = drv_timer_now_us();
    blink_on     = false;
    flash_active = false;
    result_shown = false;
    knock_digit  = 0U;
}

void app_ui_on_state(fsm_state_t state)
{
    current     = state;
    blink_ref   = drv_timer_now_us();
    blink_on    = false;
    knock_digit = 0U;

    drv_gpio_led_write(LED_RED, false);
    drv_gpio_led_write(LED_YELLOW, false);
    drv_gpio_led_write(LED_GREEN, false);

    switch (state)
    {
        case FSM_IDLE_LOCKED:
            drv_gpio_led_write(LED_RED, true);
            drv_gpio_seg_write(DRV_GPIO_SEG_BLANK);
            break;

        case FSM_LISTENING:
            drv_gpio_led_write(LED_YELLOW, true);
            break;

        case FSM_UNLOCKED:
            drv_gpio_led_write(LED_GREEN, true);
            break;

        case FSM_PROFILE_SELECT:
        case FSM_WELCOME:
            drv_gpio_led_write(LED_GREEN, true);
            drv_gpio_led_write(LED_YELLOW, true);
            drv_gpio_seg_write(DRV_GPIO_SEG_BLANK);
            break;

        case FSM_LOCKOUT:
        case FSM_ENROLL_FIRST:
        case FSM_ENROLL_CONFIRM:
        default:
            /* handled by the blink logic in app_ui_task */
            break;
    }
}

void app_ui_set_threat(threat_level_t level)
{
    threat = level;

    if ((current == FSM_IDLE_LOCKED) && (level == THREAT_CALM))
    {
        drv_gpio_led_write(LED_RED, true);   /* back to solid */
    }
}

void app_ui_on_knock(uint8_t count)
{
    knock_digit = count;
    drv_gpio_seg_write(count);

    drv_gpio_led_write(LED_BLUE, true);
    flash_until  = drv_timer_now_us() + KNOCK_FLASH_US;
    flash_active = true;
}

void app_ui_on_result(bool granted)
{
    /* A short, unmistakable confirmation before the state's own indicator
     * takes over. Without it a denial that returns straight to IDLE looks
     * identical to nothing having happened at all.                       */
    drv_gpio_led_write(granted ? LED_GREEN : LED_RED, true);
    result_until = drv_timer_now_us() + RESULT_HOLD_US;
    result_shown = true;
}

void app_ui_task(uint32_t now_us, uint8_t remaining_s)
{
    /* --- blue: knock flash, or heartbeat while idle --------------------- */
    if (flash_active)
    {
        if (passed(now_us, flash_until))
        {
            drv_gpio_led_write(LED_BLUE, false);
            flash_active = false;
        }
    }
    else if (current == FSM_IDLE_LOCKED)
    {
        const uint32_t phase = (uint32_t)(now_us - blink_ref);

        if (phase >= HEARTBEAT_US)
        {
            blink_ref = now_us;
            drv_gpio_led_write(LED_BLUE, true);
        }
        else if (phase >= HEARTBEAT_ON_US)
        {
            drv_gpio_led_write(LED_BLUE, false);
        }
        else
        {
            /* inside the short on-pulse */
        }
    }
    else
    {
        drv_gpio_led_write(LED_BLUE, false);
    }

    if (result_shown && passed(now_us, result_until))
    {
        result_shown = false;
        app_ui_on_state(current);
    }

    /* --- blinking states ------------------------------------------------ */
    switch (current)
    {
        case FSM_LOCKOUT:
        {
            if ((uint32_t)(now_us - blink_ref) >= BLINK_FAST_US)
            {
                blink_ref = now_us;
                blink_on  = !blink_on;
                drv_gpio_led_write(LED_RED, blink_on);
            }

            /* One digit only, so seconds above nine are shown in tens
             * (an 80 s lockout starts at 8), and the last nine seconds
             * count down individually.                                  */
            if (remaining_s > 9U)
            {
                const uint8_t tens = (uint8_t)(remaining_s / 10U);

                drv_gpio_seg_write((tens > 9U) ? (uint8_t)9U : tens);
            }
            else
            {
                drv_gpio_seg_write(remaining_s);
            }
            break;
        }

        case FSM_ENROLL_FIRST:
        case FSM_ENROLL_CONFIRM:
        {
            const uint32_t period = (current == FSM_ENROLL_FIRST)
                                  ? BLINK_SLOW_US : BLINK_FAST_US;

            if ((uint32_t)(now_us - blink_ref) >= period)
            {
                blink_ref = now_us;
                blink_on  = !blink_on;
                drv_gpio_led_write(LED_YELLOW, blink_on);
            }
            break;
        }

        case FSM_UNLOCKED:
            drv_gpio_seg_write((remaining_s > 9U) ? (uint8_t)9U : remaining_s);

            if (!result_shown)
            {
                if (fsm_lock_relock_paused())
                {
                    if ((uint32_t)(now_us - blink_ref) >= BLINK_SLOW_US)
                    {
                        blink_ref = now_us;
                        blink_on  = !blink_on;
                        drv_gpio_led_write(LED_GREEN, blink_on);
                    }
                }
                else
                {
                    drv_gpio_led_write(LED_GREEN, true);
                }
            }
            break;

        case FSM_LISTENING:
            drv_gpio_seg_write(knock_digit);
            break;

        case FSM_PROFILE_SELECT:
            /* profile number 1..4, as on the OLED */
            drv_gpio_seg_write((uint8_t)(fsm_lock_profile_candidate() + 1U));
            break;

        case FSM_IDLE_LOCKED:
            if ((threat != THREAT_CALM) && !result_shown)
            {
                const uint32_t period = (threat == THREAT_ALERT)
                                      ? BLINK_SLOW_US : BLINK_FAST_US;

                if ((uint32_t)(now_us - red_ref) >= period)
                {
                    red_ref = now_us;
                    red_on  = !red_on;
                    drv_gpio_led_write(LED_RED, red_on);
                }
            }
            break;

        default:
            break;
    }
}
