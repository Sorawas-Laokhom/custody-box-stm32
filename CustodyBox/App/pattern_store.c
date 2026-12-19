/**
 * @file    pattern_store.c
 * @brief   Append-only record log in flash sector 7, protected by CRC-32.
 *
 * RECORD (8 words = 32 bytes)
 *   w0      MAGIC "KNCK"         marks a slot as used by this format
 *   w1      sequence number      newer record = higher number
 *   w2      knock_count | interval_count << 8 | FORMAT << 16 | profile << 24
 *           (records written before profiles existed have 0 there, which
 *           is GENERAL, so they still load)
 *   w3..w6  shares, two 16-bit values per word (8 intervals maximum)
 *   w7      CRC-32 of w0..w6
 *
 * WHY APPEND INSTEAD OF OVERWRITE
 * Flash bits can only be programmed from 1 to 0; rewriting a record in
 * place means erasing the whole 128 KB sector first, which freezes the CPU
 * for 1-2 s and wears the sector. Appending uses a fresh blank slot each
 * time, so an erase happens once every 4096 saves.
 *
 * WHY THE CRC
 * If power fails halfway through programming, the slot holds part of a
 * record. The CRC will not match, the loader skips that slot, and the
 * previous record, still intact, is used. The box never runs on a
 * half-written pattern, and it never loses the old one because of a
 * failed save.
 */

#include "pattern_store.h"
#include "drv_flash.h"
#include "drv_crc.h"
#include "drv_iwdg.h"
#include "app_config.h"
#include <stddef.h>

#define REC_WORDS       ((uint16_t)8U)
#define REC_BYTES       ((uint32_t)REC_WORDS * 4U)
#define SLOT_COUNT      ((uint16_t)(DRV_FLASH_DATA_SIZE / REC_BYTES))  /* 4096 */

#define REC_MAGIC       ((uint32_t)0x4B434E4BU)   /* "KNCK" in memory order */
#define REC_FORMAT      ((uint32_t)1U)
#define BLANK_WORD      ((uint32_t)0xFFFFFFFFU)

/** Watchdog timeout while erasing. Datasheet: 128 KB erase <= 2 s. LSI can
 *  run fast (up to ~47 kHz), shortening the real timeout to ~0.7x, so the
 *  nominal value is chosen well above 2 s / 0.7.                         */
#define ERASE_WDG_MS    ((uint32_t)6000U)

static uint16_t next_free = 0U;      /* first blank slot after the scan   */
static uint32_t last_seq  = 0U;

/* "Freshly flashed" marker, see pattern_store.h. const puts it in flash
 * inside the image (it is blank there exactly like erased flash); volatile
 * stops the compiler from replacing the read with the constant 0xFFFFFFFF,
 * which it would otherwise be entitled to do. Once the firmware programs
 * it to 0, the read sees the real flash contents.                       */
static const volatile uint32_t fresh_flash_marker = 0xFFFFFFFFU;
#define MARKER_USED     ((uint32_t)0U)

/** @brief true on the first start of a newly flashed image. */
static bool is_fresh_flash(void)
{
    return (fresh_flash_marker == BLANK_WORD);
}

/**
 * @brief Forget the old key, then mark this image as started.
 *
 * Order matters: erase first, mark second. If power fails between the
 * two, the next start still sees the marker blank and erases again,
 * so a half-done "forget" can never leave the old key usable.
 */
static bool forget_key_after_flash(void)
{
    const uint32_t used = MARKER_USED;
    bool           ok;

    ok = drv_flash_erase_sector(DRV_FLASH_DATA_SECTOR);

    if (ok)
    {
        /* Programming 1 -> 0 needs no erase, and changes nothing else in
         * the code sector: only this one word is written.              */
        ok = drv_flash_program((uint32_t)&fresh_flash_marker, &used, 1U);
    }

    return ok;
}

static const uint32_t *slot_ptr(uint16_t slot)
{
    return (const uint32_t *)(DRV_FLASH_DATA_BASE + ((uint32_t)slot * REC_BYTES));
}

static bool slot_is_blank(uint16_t slot)
{
    const uint32_t *w     = slot_ptr(slot);
    bool            blank = true;
    uint16_t        i;

    for (i = 0U; (i < REC_WORDS) && blank; i++)
    {
        blank = (w[i] == BLANK_WORD);
    }

    return blank;
}

/** @brief Unpack a record; false if anything about it is not plausible. */
static bool decode(const uint32_t *w, knock_pattern_t *out, uint8_t *profile)
{
    bool ok = false;

    if ((w[0] == REC_MAGIC)
        && (drv_crc_compute(w, (uint16_t)(REC_WORDS - 1U)) == w[REC_WORDS - 1U])
        && (((w[2] >> 16) & 0xFFU) == REC_FORMAT))
    {
        const uint8_t knocks    = (uint8_t)(w[2] & 0xFFU);
        const uint8_t intervals = (uint8_t)((w[2] >> 8) & 0xFFU);

        /* The CRC proves the bits are the ones written. These checks
         * guard against a record written by a different firmware build
         * with other limits.                                          */
        if ((knocks >= CFG_KNOCK_MIN) && (knocks <= CFG_KNOCK_MAX)
            && (intervals == (uint8_t)(knocks - 1U)))
        {
            uint8_t  i;
            uint32_t sum = 0U;

            out->knock_count    = knocks;
            out->interval_count = intervals;
            *profile            = (uint8_t)(w[2] >> 24);

            for (i = 0U; i < KNOCK_INTERVAL_MAX; i++)
            {
                const uint32_t word = w[3U + ((uint32_t)i / 2U)];

                out->share_x1000[i] = (uint16_t)(((i % 2U) == 0U)
                                                 ? (word & 0xFFFFU)
                                                 : (word >> 16));
                if (i < intervals)
                {
                    sum += (uint32_t)out->share_x1000[i];
                }
            }

            /* Shares are fractions of the whole sequence: they sum to
             * about 1000 (rounding). Anything else is not a pattern.  */
            ok = ((sum >= 980U) && (sum <= 1020U));
        }
    }

    return ok;
}

static void encode(const knock_pattern_t *p, uint8_t profile, uint32_t seq, uint32_t *w)
{
    uint8_t i;

    w[0] = REC_MAGIC;
    w[1] = seq;
    w[2] = (uint32_t)p->knock_count
         | ((uint32_t)p->interval_count << 8)
         | (REC_FORMAT << 16)
         | ((uint32_t)profile << 24);

    for (i = 0U; i < 4U; i++)
    {
        const uint8_t  lo_i = (uint8_t)(i * 2U);
        const uint8_t  hi_i = (uint8_t)(lo_i + 1U);
        const uint16_t lo   = (lo_i < p->interval_count) ? p->share_x1000[lo_i] : 0U;
        const uint16_t hi   = (hi_i < p->interval_count) ? p->share_x1000[hi_i] : 0U;

        w[3U + i] = (uint32_t)lo | ((uint32_t)hi << 16);
    }

    w[REC_WORDS - 1U] = drv_crc_compute(w, (uint16_t)(REC_WORDS - 1U));
}

store_status_t pattern_store_load(knock_pattern_t *out, uint8_t *profile_out)
{
    store_status_t  status   = STORE_EMPTY;
    bool            found    = false;
    bool            any_used = false;
    uint16_t        slot;
    knock_pattern_t candidate;
    uint8_t         cand_profile = 0U;

    if (profile_out != NULL)
    {
        *profile_out = 0U;    /* GENERAL unless a record says otherwise */
    }

    drv_crc_init();

    next_free = SLOT_COUNT;   /* "full" until a blank slot is seen */
    last_seq  = 0U;

    if (is_fresh_flash())
    {
        /* The watchdog is not running yet at this point of start-up,
         * so the 1-2 s erase needs no stretched timeout.             */
        /* If the erase failed, "full" forces a fresh erase before the
         * next save instead of programming over old data.             */
        next_free = forget_key_after_flash() ? 0U : SLOT_COUNT;
        return STORE_NEW_FIRMWARE;
    }

    for (slot = 0U; slot < SLOT_COUNT; slot++)
    {
        if (slot_is_blank(slot))
        {
            /* Records are appended in order, so the first blank slot is
             * where the next one goes and nothing lies beyond it.     */
            next_free = slot;
            break;
        }

        any_used = true;

        if (decode(slot_ptr(slot), &candidate, &cand_profile))
        {
            const uint32_t seq = slot_ptr(slot)[1];

            if (!found || (seq > last_seq))
            {
                found    = true;
                last_seq = seq;

                if (out != NULL)
                {
                    *out = candidate;
                }

                if (profile_out != NULL)
                {
                    *profile_out = cand_profile;
                }
            }
        }
        /* else: torn or foreign slot, skipped but still counted as used */
    }

    if (found)
    {
        status = STORE_LOADED;
    }
    else if (any_used)
    {
        status = STORE_CORRUPT;
    }
    else
    {
        status = STORE_EMPTY;
    }

    return status;
}

bool pattern_store_save(const knock_pattern_t *pattern, uint8_t profile)
{
    uint32_t rec[REC_WORDS];
    bool     ok = false;

    if (pattern == NULL)
    {
        return false;
    }

    if (next_free >= SLOT_COUNT)
    {
        /* Sector full: erase it. The CPU is frozen for up to 2 s, so the
         * watchdog is stretched first and restored afterwards. This is
         * the only place the timeout ever changes.                    */
        drv_iwdg_set_timeout(ERASE_WDG_MS);
        ok = drv_flash_erase_sector(DRV_FLASH_DATA_SECTOR);
        drv_iwdg_set_timeout(CFG_IWDG_TIMEOUT_MS);

        if (!ok)
        {
            return false;
        }

        next_free = 0U;
    }

    last_seq++;
    encode(pattern, profile, last_seq, rec);

    ok = drv_flash_program(DRV_FLASH_DATA_BASE + ((uint32_t)next_free * REC_BYTES),
                           rec, REC_WORDS);

    /* Consumed even on failure: a slot that failed verification is not
     * blank any more and must not be programmed a second time.          */
    next_free++;

    return ok;
}

uint16_t pattern_store_slots_used(void)
{
    return next_free;
}
