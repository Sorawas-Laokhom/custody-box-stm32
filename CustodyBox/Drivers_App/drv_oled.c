/**
 * @file    drv_oled.c
 * @brief   SSD1306 driver: framebuffer, 5x7 text, page-by-page refresh.
 *
 * Memory layout of the SSD1306: the 64 rows are grouped into 8 "pages" of
 * 8 rows each. One byte covers one column of one page, least significant bit
 * at the top. So pixel (x, y) is bit (y % 8) of byte [ (y / 8) * 128 + x ].
 *
 * The font table is the classic 5x7 glyph set from the Adafruit GFX library
 * (BSD licence), printable ASCII 0x20..0x7E only.
 */

#include "drv_oled.h"
#include "drv_i2c.h"
#include "drv_timer.h"
#include <stddef.h>

#define OLED_ADDR        ((uint8_t)0x3CU)
#define CTRL_COMMAND     ((uint8_t)0x00U)   /* following bytes are commands */
#define CTRL_DATA        ((uint8_t)0x40U)   /* following bytes are pixels   */

#define PAGES            ((uint8_t)8U)
#define FB_SIZE          ((uint16_t)1024U)

#define FONT_FIRST       ((uint8_t)0x20U)
#define FONT_LAST        ((uint8_t)0x7EU)
#define FONT_W           ((uint8_t)5U)

static const uint8_t font5x7[95][5] =
{
    {0x00, 0x00, 0x00, 0x00, 0x00},  /*   */
    {0x00, 0x00, 0x5F, 0x00, 0x00},  /* ! */
    {0x00, 0x07, 0x00, 0x07, 0x00},  /* " */
    {0x14, 0x7F, 0x14, 0x7F, 0x14},  /* # */
    {0x24, 0x2A, 0x7F, 0x2A, 0x12},  /* $ */
    {0x23, 0x13, 0x08, 0x64, 0x62},  /* % */
    {0x36, 0x49, 0x56, 0x20, 0x50},  /* & */
    {0x00, 0x08, 0x07, 0x03, 0x00},  /* quote */
    {0x00, 0x1C, 0x22, 0x41, 0x00},  /* ( */
    {0x00, 0x41, 0x22, 0x1C, 0x00},  /* ) */
    {0x2A, 0x1C, 0x7F, 0x1C, 0x2A},  /* star */
    {0x08, 0x08, 0x3E, 0x08, 0x08},  /* + */
    {0x00, 0x80, 0x70, 0x30, 0x00},  /* , */
    {0x08, 0x08, 0x08, 0x08, 0x08},  /* - */
    {0x00, 0x00, 0x60, 0x60, 0x00},  /* . */
    {0x20, 0x10, 0x08, 0x04, 0x02},  /* / */
    {0x3E, 0x51, 0x49, 0x45, 0x3E},  /* 0 */
    {0x00, 0x42, 0x7F, 0x40, 0x00},  /* 1 */
    {0x72, 0x49, 0x49, 0x49, 0x46},  /* 2 */
    {0x21, 0x41, 0x49, 0x4D, 0x33},  /* 3 */
    {0x18, 0x14, 0x12, 0x7F, 0x10},  /* 4 */
    {0x27, 0x45, 0x45, 0x45, 0x39},  /* 5 */
    {0x3C, 0x4A, 0x49, 0x49, 0x31},  /* 6 */
    {0x41, 0x21, 0x11, 0x09, 0x07},  /* 7 */
    {0x36, 0x49, 0x49, 0x49, 0x36},  /* 8 */
    {0x46, 0x49, 0x49, 0x29, 0x1E},  /* 9 */
    {0x00, 0x00, 0x14, 0x00, 0x00},  /* : */
    {0x00, 0x40, 0x34, 0x00, 0x00},  /* ; */
    {0x00, 0x08, 0x14, 0x22, 0x41},  /* < */
    {0x14, 0x14, 0x14, 0x14, 0x14},  /* = */
    {0x00, 0x41, 0x22, 0x14, 0x08},  /* > */
    {0x02, 0x01, 0x59, 0x09, 0x06},  /* ? */
    {0x3E, 0x41, 0x5D, 0x59, 0x4E},  /* @ */
    {0x7C, 0x12, 0x11, 0x12, 0x7C},  /* A */
    {0x7F, 0x49, 0x49, 0x49, 0x36},  /* B */
    {0x3E, 0x41, 0x41, 0x41, 0x22},  /* C */
    {0x7F, 0x41, 0x41, 0x41, 0x3E},  /* D */
    {0x7F, 0x49, 0x49, 0x49, 0x41},  /* E */
    {0x7F, 0x09, 0x09, 0x09, 0x01},  /* F */
    {0x3E, 0x41, 0x41, 0x51, 0x73},  /* G */
    {0x7F, 0x08, 0x08, 0x08, 0x7F},  /* H */
    {0x00, 0x41, 0x7F, 0x41, 0x00},  /* I */
    {0x20, 0x40, 0x41, 0x3F, 0x01},  /* J */
    {0x7F, 0x08, 0x14, 0x22, 0x41},  /* K */
    {0x7F, 0x40, 0x40, 0x40, 0x40},  /* L */
    {0x7F, 0x02, 0x1C, 0x02, 0x7F},  /* M */
    {0x7F, 0x04, 0x08, 0x10, 0x7F},  /* N */
    {0x3E, 0x41, 0x41, 0x41, 0x3E},  /* O */
    {0x7F, 0x09, 0x09, 0x09, 0x06},  /* P */
    {0x3E, 0x41, 0x51, 0x21, 0x5E},  /* Q */
    {0x7F, 0x09, 0x19, 0x29, 0x46},  /* R */
    {0x26, 0x49, 0x49, 0x49, 0x32},  /* S */
    {0x03, 0x01, 0x7F, 0x01, 0x03},  /* T */
    {0x3F, 0x40, 0x40, 0x40, 0x3F},  /* U */
    {0x1F, 0x20, 0x40, 0x20, 0x1F},  /* V */
    {0x3F, 0x40, 0x38, 0x40, 0x3F},  /* W */
    {0x63, 0x14, 0x08, 0x14, 0x63},  /* X */
    {0x03, 0x04, 0x78, 0x04, 0x03},  /* Y */
    {0x61, 0x59, 0x49, 0x4D, 0x43},  /* Z */
    {0x00, 0x7F, 0x41, 0x41, 0x41},  /* [ */
    {0x02, 0x04, 0x08, 0x10, 0x20},  /* backslash */
    {0x00, 0x41, 0x41, 0x41, 0x7F},  /* ] */
    {0x04, 0x02, 0x01, 0x02, 0x04},  /* ^ */
    {0x40, 0x40, 0x40, 0x40, 0x40},  /* _ */
    {0x00, 0x03, 0x07, 0x08, 0x00},  /* ` */
    {0x20, 0x54, 0x54, 0x78, 0x40},  /* a */
    {0x7F, 0x28, 0x44, 0x44, 0x38},  /* b */
    {0x38, 0x44, 0x44, 0x44, 0x28},  /* c */
    {0x38, 0x44, 0x44, 0x28, 0x7F},  /* d */
    {0x38, 0x54, 0x54, 0x54, 0x18},  /* e */
    {0x00, 0x08, 0x7E, 0x09, 0x02},  /* f */
    {0x18, 0xA4, 0xA4, 0x9C, 0x78},  /* g */
    {0x7F, 0x08, 0x04, 0x04, 0x78},  /* h */
    {0x00, 0x44, 0x7D, 0x40, 0x00},  /* i */
    {0x20, 0x40, 0x40, 0x3D, 0x00},  /* j */
    {0x7F, 0x10, 0x28, 0x44, 0x00},  /* k */
    {0x00, 0x41, 0x7F, 0x40, 0x00},  /* l */
    {0x7C, 0x04, 0x78, 0x04, 0x78},  /* m */
    {0x7C, 0x08, 0x04, 0x04, 0x78},  /* n */
    {0x38, 0x44, 0x44, 0x44, 0x38},  /* o */
    {0xFC, 0x18, 0x24, 0x24, 0x18},  /* p */
    {0x18, 0x24, 0x24, 0x18, 0xFC},  /* q */
    {0x7C, 0x08, 0x04, 0x04, 0x08},  /* r */
    {0x48, 0x54, 0x54, 0x54, 0x24},  /* s */
    {0x04, 0x04, 0x3F, 0x44, 0x24},  /* t */
    {0x3C, 0x40, 0x40, 0x20, 0x7C},  /* u */
    {0x1C, 0x20, 0x40, 0x20, 0x1C},  /* v */
    {0x3C, 0x40, 0x30, 0x40, 0x3C},  /* w */
    {0x44, 0x28, 0x10, 0x28, 0x44},  /* x */
    {0x4C, 0x90, 0x90, 0x90, 0x7C},  /* y */
    {0x44, 0x64, 0x54, 0x4C, 0x44},  /* z */
    {0x00, 0x08, 0x36, 0x41, 0x00},  /* { */
    {0x00, 0x00, 0x77, 0x00, 0x00},  /* | */
    {0x00, 0x41, 0x36, 0x08, 0x00},  /* } */
    {0x02, 0x01, 0x02, 0x04, 0x02},  /* ~ */
};

/* A short "refresh" set of commands is re-sent this often. If the
 * controller was reset by a supply glitch it comes back within this time
 * instead of staying dark until the next power cycle.
 *
 * FLICKER FIX: the keep-alive used to re-send the WHOLE power-up sequence
 * every second. That includes the oscillator (D5) and the DC-DC / charge
 * pump (AD 8B or 8D 14) commands, and re-issuing those to a running panel
 * restarts its analog circuits: the screen dips for a moment, once per
 * second. The keep-alive now sends only register-style settings that do
 * not touch the analog side (keepalive_seq below). The full sequence is
 * used at power-up and after a transfer error only.                     */
#ifndef DRV_OLED_KEEPALIVE_US
#define DRV_OLED_KEEPALIVE_US   ((uint32_t)2000000U)
#endif

/* Consecutive failed transfers before the bus and the display are
 * reinitialised from scratch.                                          */
#define ERR_LIMIT        ((uint8_t)3U)

static uint8_t fb[FB_SIZE];
/* What the panel is showing right now, as far as we know. Pages are sent
 * only when fb differs from it, so an unchanged screen causes no traffic
 * and cannot glitch no matter how often the application redraws.       */
static uint8_t shown[FB_SIZE];
static uint8_t dirty_mask = 0U;     /* bit n set = page n must be sent */
static uint8_t next_page  = 0U;
static bool    present    = false;

static uint32_t keepalive_ref = 0U;
static uint8_t  keepalive_count = 0U;
static uint8_t  err_run       = 0U;
static uint16_t err_total     = 0U;
static uint16_t reinit_total  = 0U;

static bool     resync_pending = false;
static uint32_t resync_at      = 0U;

#if (DRV_OLED_CONTROLLER == DRV_OLED_CTRL_SH1106)

/* SH1106: visible area starts at RAM column 2 of 132. */
#define COL_OFFSET       ((uint8_t)2U)

static const uint8_t init_seq[] =
{
    0xAEU,              /* display off while configuring                  */
    0xD5U, 0x80U,       /* clock divide ratio / oscillator frequency      */
    0xA8U, 0x3FU,       /* multiplex ratio: 64 rows                       */
    0xD3U, 0x00U,       /* no vertical offset                             */
    0x40U,              /* start line 0                                   */
    0xADU, 0x8BU,       /* DC-DC converter ON (SH1106 equivalent of 8D 14) */
    0xA1U,              /* segment remap                                  */
    0xC8U,              /* COM scan from bottom: with A1, text upright    */
    0xDAU, 0x12U,       /* COM pins configuration                         */
    0x81U, 0xCFU,       /* contrast                                       */
    0xD9U, 0x1FU,       /* pre-charge period                              */
    0xDBU, 0x40U,       /* VCOM deselect level                            */
    0xA4U,              /* display follows RAM                            */
    0xA6U,              /* normal, not inverted                           */
    0xAFU               /* display on                                     */
};

/* Keep-alive: settings that differ from the SH1106 reset defaults, with no
 * analog restart. DC-DC is ON by default after reset, so it is not needed. */
static const uint8_t keepalive_seq[] =
{
    0xA1U, 0xC8U,       /* orientation                                    */
    0x81U, 0xCFU,       /* contrast                                       */
    0xA4U, 0xA6U,       /* follow RAM, not inverted                       */
    0xAFU               /* display on (no-op if already on)               */
};

#else

#define COL_OFFSET       ((uint8_t)0U)

static const uint8_t init_seq[] =
{
    0xAEU,              /* display off while configuring                  */
    0xD5U, 0x80U,       /* clock divide ratio / oscillator frequency      */
    0xA8U, 0x3FU,       /* multiplex ratio: 64 rows                       */
    0xD3U, 0x00U,       /* no vertical offset                             */
    0x40U,              /* start line 0                                   */
    0x8DU, 0x14U,       /* charge pump ON: required on 3.3 V modules      */
    0x20U, 0x02U,       /* page addressing mode (same scheme as SH1106)   */
    0xA1U,              /* segment remap                                  */
    0xC8U,              /* COM scan from bottom: with A1, text upright    */
    0xDAU, 0x12U,       /* COM pins configuration                         */
    0x81U, 0xCFU,       /* contrast                                       */
    0xD9U, 0xF1U,       /* pre-charge period                              */
    0xDBU, 0x40U,       /* VCOMH deselect level                           */
    0xA4U,              /* display follows RAM                            */
    0xA6U,              /* normal, not inverted                           */
    0xAFU               /* display on                                     */
};

/* SSD1306: the charge pump is OFF after reset, so it has to be here. */
static const uint8_t keepalive_seq[] =
{
    0x8DU, 0x14U,       /* charge pump on                                 */
    0xA1U, 0xC8U,       /* orientation                                    */
    0x81U, 0xCFU,       /* contrast                                       */
    0xA4U, 0xA6U,       /* follow RAM, not inverted                       */
    0xAFU               /* display on                                     */
};

#endif

/** @brief Send the short, flicker-free refresh set. */
static bool send_keepalive(void)
{
    return (drv_i2c_write_prefixed(OLED_ADDR, CTRL_COMMAND,
                                   keepalive_seq,
                                   (uint16_t)sizeof(keepalive_seq)) == DRV_I2C_OK);
}

/** @brief Mark every page for sending, whatever the shadow copy says. */
static void force_full_redraw(void)
{
    dirty_mask = 0xFFU;
    next_page  = 0U;
}

/** @brief Send the power-up sequence; skip_off leaves the panel lit. */
static bool send_config(bool skip_off)
{
    /* init_seq[0] is 0xAE, display OFF. The keep-alive skips it, otherwise
     * every refresh would blink the screen.                             */
    const uint8_t  first = skip_off ? 1U : 0U;
    const uint16_t len   = (uint16_t)(sizeof(init_seq) - first);

    return (drv_i2c_write_prefixed(OLED_ADDR, CTRL_COMMAND,
                                   &init_seq[first], len) == DRV_I2C_OK);
}

/**
 * @brief Count a failed transfer; rebuild everything after a short run.
 *
 * A corrupted transfer can leave the bus hung or the display misconfigured.
 * Rather than stay dark, the driver resets the I2C peripheral (including the
 * stuck-bus recovery), re-sends the full configuration and queues a full
 * redraw. The counters make the event visible instead of silently hidden.
 */
static void note_error(void)
{
    err_total++;
    err_run++;

    if (err_run >= ERR_LIMIT)
    {
        err_run = 0U;
        reinit_total++;

        drv_i2c_init();
        (void)send_config(false);
        force_full_redraw();
    }
}

bool drv_oled_init(void)
{
    present = drv_i2c_probe(OLED_ADDR);

    if (present)
    {
        if (drv_i2c_write_prefixed(OLED_ADDR, CTRL_COMMAND,
                                   init_seq, (uint16_t)sizeof(init_seq)) != DRV_I2C_OK)
        {
            present = false;
        }
    }

    drv_oled_clear();
    force_full_redraw();
    keepalive_ref = drv_timer_now_us();

    return present;
}

void drv_oled_request_resync(uint32_t delay_us)
{
    /* A later request replaces an earlier one: resync once, after the last
     * disturbance has had time to settle.                               */
    resync_at      = drv_timer_now_us() + delay_us;
    resync_pending = true;
}

void drv_oled_stats(uint16_t *errors, uint16_t *reinits)
{
    if (errors != NULL)
    {
        *errors = err_total;
    }

    if (reinits != NULL)
    {
        *reinits = reinit_total;
    }
}

bool drv_oled_present(void)
{
    return present;
}

void drv_oled_clear(void)
{
    uint16_t i;

    for (i = 0U; i < FB_SIZE; i++)
    {
        fb[i] = 0U;
    }
}

void drv_oled_pixel(uint8_t x, uint8_t y, bool on)
{
    if ((x < DRV_OLED_WIDTH) && (y < DRV_OLED_HEIGHT))
    {
        const uint16_t idx = (uint16_t)(((uint16_t)(y / 8U) * DRV_OLED_WIDTH) + x);
        const uint8_t  bit = (uint8_t)(1U << (y % 8U));

        if (on)
        {
            fb[idx] |= bit;
        }
        else
        {
            fb[idx] &= (uint8_t)~bit;
        }
    }
}

void drv_oled_rect(uint8_t x, uint8_t y, uint8_t w, uint8_t h, bool filled)
{
    uint8_t i;
    uint8_t j;

    for (j = 0U; j < h; j++)
    {
        for (i = 0U; i < w; i++)
        {
            const bool edge = (i == 0U) || (j == 0U) || (i == (w - 1U)) || (j == (h - 1U));

            if (filled || edge)
            {
                drv_oled_pixel((uint8_t)(x + i), (uint8_t)(y + j), true);
            }
        }
    }
}

void drv_oled_text(uint8_t x, uint8_t y, const char *text, uint8_t scale)
{
    uint8_t cx = x;
    uint8_t s  = (scale == 0U) ? 1U : scale;

    if (text == NULL)
    {
        return;
    }

    while ((*text != '\0') && (cx < DRV_OLED_WIDTH))
    {
        uint8_t c = (uint8_t)*text;
        uint8_t col;

        if ((c < FONT_FIRST) || (c > FONT_LAST))
        {
            c = (uint8_t)'?';
        }

        for (col = 0U; col < FONT_W; col++)
        {
            const uint8_t bits = font5x7[c - FONT_FIRST][col];
            uint8_t       row;

            for (row = 0U; row < 7U; row++)
            {
                if ((bits & (uint8_t)(1U << row)) != 0U)
                {
                    if (s == 1U)
                    {
                        drv_oled_pixel((uint8_t)(cx + col), (uint8_t)(y + row), true);
                    }
                    else
                    {
                        drv_oled_rect((uint8_t)(cx + (col * s)), (uint8_t)(y + (row * s)),
                                      s, s, true);
                    }
                }
            }
        }

        cx = (uint8_t)(cx + ((FONT_W + 1U) * s));
        text++;
    }
}

void drv_oled_show(void)
{
    uint8_t page;

    /* Queue only the pages whose content actually changed. */
    for (page = 0U; page < PAGES; page++)
    {
        const uint16_t base = (uint16_t)page * DRV_OLED_WIDTH;
        uint16_t       i;
        bool           differs = false;

        for (i = 0U; (i < DRV_OLED_WIDTH) && !differs; i++)
        {
            differs = (fb[base + i] != shown[base + i]);
        }

        if (differs)
        {
            dirty_mask |= (uint8_t)(1U << page);
        }
    }
}

bool drv_oled_task(void)
{
    if (!present)
    {
        return false;
    }

    /* Requested resync: the application knows when it has just switched a
     * heavy load (servo, buzzer) and asks for the panel to be restored
     * shortly after, instead of waiting for the periodic keep-alive.     */
    if (resync_pending && ((uint32_t)(drv_timer_now_us() - resync_at) < 0x80000000U))
    {
        resync_pending = false;
        keepalive_ref  = drv_timer_now_us();

        if (send_keepalive())
        {
            err_run = 0U;
            force_full_redraw();    /* RAM may be garbage after a reset */
        }
        else
        {
            note_error();
        }

        return (dirty_mask != 0U);
    }

    /* Keep-alive, on its own: one I2C job per call keeps the worst-case
     * blocking time of the main loop bounded.                          */
    if ((DRV_OLED_KEEPALIVE_US > 0U)
        && drv_timer_is_expired(keepalive_ref, DRV_OLED_KEEPALIVE_US))
    {
        keepalive_ref = drv_timer_now_us();

        if (send_keepalive())
        {
            err_run = 0U;

            /* Every fifth keep-alive also rewrites the whole picture. Same
             * bytes as already shown, so nothing visible changes, but a
             * panel that reset itself gets its image back within ~10 s. */
            keepalive_count++;
            if (keepalive_count >= 5U)
            {
                keepalive_count = 0U;
                force_full_redraw();
            }
        }
        else
        {
            note_error();
        }

        return (dirty_mask != 0U);
    }

    if (dirty_mask != 0U)
    {
        bool ok = false;

        while ((dirty_mask & (uint8_t)(1U << next_page)) == 0U)
        {
            next_page = (uint8_t)((next_page + 1U) % PAGES);
        }

        {
            /* Page addressing, understood by both controllers: select the
             * page, set the start column (low nibble, then high nibble),
             * then stream 128 bytes.                                    */
            const uint8_t header[3] =
            {
                (uint8_t)(0xB0U | next_page),
                (uint8_t)(0x00U | (COL_OFFSET & 0x0FU)),
                (uint8_t)(0x10U | (uint8_t)(COL_OFFSET >> 4))
            };

            if (drv_i2c_write_prefixed(OLED_ADDR, CTRL_COMMAND, header, 3U) == DRV_I2C_OK)
            {
                ok = (drv_i2c_write_prefixed(OLED_ADDR, CTRL_DATA,
                                             &fb[(uint16_t)next_page * DRV_OLED_WIDTH],
                                             (uint16_t)DRV_OLED_WIDTH) == DRV_I2C_OK);
            }
        }

        if (ok)
        {
            const uint16_t base = (uint16_t)next_page * DRV_OLED_WIDTH;
            uint16_t       i;

            /* The panel now shows this page: remember it. */
            for (i = 0U; i < DRV_OLED_WIDTH; i++)
            {
                shown[base + i] = fb[base + i];
            }

            err_run     = 0U;
            dirty_mask &= (uint8_t)~(uint8_t)(1U << next_page);
            next_page   = (uint8_t)((next_page + 1U) % PAGES);
        }
        else
        {
            /* The page stays dirty and is retried on the next call. */
            note_error();
        }
    }

    return (dirty_mask != 0U);
}
