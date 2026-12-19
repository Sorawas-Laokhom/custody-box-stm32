/**
 * @file    drv_oled.h
 * @brief   SSD1306 128x64 OLED over I2C, with a RAM framebuffer.
 *
 * Drawing never touches the bus. Every primitive edits a 1024-byte copy of
 * the screen in RAM, and drv_oled_task() moves that copy to the display one
 * 128-byte page at a time.
 *
 * Why one page per call: a full frame is about 25 ms of I2C at 381 kHz, while
 * the main loop must collect an ADC block every 8 ms or lose knock samples.
 * One page is about 3.2 ms. Splitting the refresh this way keeps the worst
 * blocking time of the loop bounded and well inside the ADC deadline, at the
 * cost of a full refresh taking eight loop iterations instead of one.
 */

#ifndef DRV_OLED_H
#define DRV_OLED_H

#include <stdint.h>
#include <stdbool.h>

/**
 * Display controller fitted to the module.
 *
 * SSD1306 and SH1106 modules look identical, share address 0x3C and both
 * answer the probe, but they are NOT command compatible:
 *   - SH1106 has 132 columns of RAM; the visible 128 start at column 2
 *   - SH1106 lacks the SSD1306 address-window commands (0x21 / 0x22) and
 *     the horizontal addressing mode, and misreads their parameter bytes
 *     as other commands (0x7F becomes "start line 63")
 *   - the charge pump is enabled by a different command on each
 *
 * 1.3 inch modules are almost always SH1106; 0.96 inch ones SSD1306.
 * The refresh below uses page addressing, which both chips support, so only
 * the column offset and the power-up sequence depend on this choice.
 */
#define DRV_OLED_CTRL_SSD1306   (0)
#define DRV_OLED_CTRL_SH1106    (1)

#ifndef DRV_OLED_CONTROLLER
#define DRV_OLED_CONTROLLER     DRV_OLED_CTRL_SH1106
#endif

#define DRV_OLED_WIDTH    ((uint8_t)128U)
#define DRV_OLED_HEIGHT   ((uint8_t)64U)

/**
 * @brief Probe the display and send its initialisation sequence.
 * @return false if no display answers at 0x3C. Every other call is then a
 *         harmless no-op, so the lock keeps working without a screen.
 */
bool drv_oled_init(void);

/** @brief True if the display was found at start-up. */
bool drv_oled_present(void);

/** @brief Blank the framebuffer. */
void drv_oled_clear(void);

/** @brief Set or clear one pixel. */
void drv_oled_pixel(uint8_t x, uint8_t y, bool on);

/** @brief Filled or outlined rectangle. */
void drv_oled_rect(uint8_t x, uint8_t y, uint8_t w, uint8_t h, bool filled);

/**
 * @brief Draw text with the built-in 5x7 font.
 * @param scale  1 = 6x8 cells (21 characters per line), 2 = 12x16.
 */
void drv_oled_text(uint8_t x, uint8_t y, const char *text, uint8_t scale);

/**
 * @brief Transfer health since start-up.
 * @param errors   failed I2C transfers to the display
 * @param reinits  times the bus and display were rebuilt after errors
 *
 * Together with the keep-alive these tell two failure modes apart:
 *   screen went dark, errors stay 0  -> the display itself was reset
 *                                       (supply glitch), the bus was fine
 *   errors and reinits climb         -> the I2C traffic was corrupted
 */
void drv_oled_stats(uint16_t *errors, uint16_t *reinits);

/**
 * @brief Re-send the configuration and redraw, after a delay.
 *
 * Called by the application right after it switches a heavy load. A supply
 * dip can reset the display controller back to its power-on defaults
 * (panel off, scan direction flipped); resyncing once the load has settled
 * restores it in a fraction of a second instead of up to the keep-alive
 * period.
 */
void drv_oled_request_resync(uint32_t delay_us);

/** @brief Mark the whole framebuffer for sending. */
void drv_oled_show(void);

/**
 * @brief Send at most one page. Call every main loop iteration.
 * @return true while pages are still waiting to be sent.
 */
bool drv_oled_task(void);

#endif /* DRV_OLED_H */
