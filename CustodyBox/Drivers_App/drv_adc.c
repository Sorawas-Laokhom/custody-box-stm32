/**
 * @file    drv_adc.c
 * @brief   Register-level ADC1 + DMA2 + TIM2 driver (CMSIS only, no HAL).
 *
 * Signal path, with no CPU involvement anywhere in it:
 *
 *   TIM2 update event (2 kHz)
 *        -> TRGO
 *        -> ADC1 runs the regular sequence (IN10, IN4, IN1, IN0)
 *        -> each result lands in ADC1->DR
 *        -> DMA2 Stream0 copies DR into the circular buffer
 *        -> interrupt once per half buffer (every 8 ms)
 *
 * Clock assumption: 16 MHz HSI, no PLL, APB1 and APB2 prescalers at 1.
 */

#include "drv_adc.h"
#include "drv_timer.h"
#include "stm32f4xx.h"
#include <stddef.h>   /* NULL */

/* ------------------------------------------------------------------------- */
/* Configuration                                                              */
/* ------------------------------------------------------------------------- */

#define ADC_CH_PIEZO        ((uint32_t)10U)   /* PC0 -> ADC1_IN10 */
#define ADC_CH_POT          ((uint32_t)4U)    /* PA4 -> ADC1_IN4  */
#define ADC_CH_LIGHT        ((uint32_t)1U)    /* PA1 -> ADC1_IN1  */
#define ADC_CH_TEMP         ((uint32_t)0U)    /* PA0 -> ADC1_IN0  */

#define PIN_PIEZO           ((uint32_t)0U)    /* PC0 */
#define PIN_POT             ((uint32_t)4U)    /* PA4 */
#define PIN_LIGHT           ((uint32_t)1U)    /* PA1 */
#define PIN_TEMP            ((uint32_t)0U)    /* PA0 */

#define MODE_ANALOG         ((uint32_t)0x03U)
#define FIELD_2BIT_MASK     ((uint32_t)0x03U)

/* TIM2: 16 MHz / (15 + 1) = 1 MHz, reload every 500 counts -> 2 kHz. */
#define TIM2_PRESCALER      ((uint32_t)15U)
#define TIM2_RELOAD         ((uint32_t)499U)

/* EXTSEL = 0b0110 selects TIM2_TRGO as the ADC regular trigger (RM0383). */
#define ADC_EXTSEL_TIM2_TRGO ((uint32_t)0x06U)

/* Sample time 480 ADC cycles. The piezo reaches the pin through a high value
 * clamp resistor, so the internal sampling capacitor needs a long window to
 * charge. Too short a window reads low and distorts the peak amplitude.     */
#define ADC_SMP_480CYCLES   ((uint32_t)0x07U)

/* Two half blocks form the circular buffer. */
#define ADC_BUF_SETS        ((uint16_t)(DRV_ADC_BLOCK_SETS * 2U))
#define ADC_BUF_LEN         ((uint16_t)(ADC_BUF_SETS * DRV_ADC_CHANNELS))

/* ------------------------------------------------------------------------- */
/* Shared state                                                               */
/* ------------------------------------------------------------------------- */

/* Written by DMA hardware, read by the main loop. */
static volatile uint16_t adc_buf[ADC_BUF_LEN];

/* Written in the ISR, read in the main loop: volatile is mandatory. */
static volatile bool     block_ready    = false;
static volatile bool     block_is_upper = false;
static volatile uint32_t block_end_us   = 0U;
static volatile uint16_t last_pot       = 0U;
static volatile uint16_t last_light     = 0U;
static volatile bool     overrun        = false;

/* ------------------------------------------------------------------------- */
/* Private helpers                                                            */
/* ------------------------------------------------------------------------- */

/** @brief Put one pin into analog mode, the only mode the ADC can read. */
static void adc_pin_to_analog(GPIO_TypeDef *port, uint32_t pin)
{
    /* Analog mode also disconnects the Schmitt trigger input, which stops the
     * digital input buffer from drawing current on a mid-level analog pin.  */
    port->MODER |= (MODE_ANALOG << (pin * 2U));
    port->PUPDR &= ~(FIELD_2BIT_MASK << (pin * 2U));  /* no pull, it would
                                                       * bias the reading   */
}

static void adc_gpio_init(void)
{
    RCC->AHB1ENR |= RCC_AHB1ENR_GPIOAEN | RCC_AHB1ENR_GPIOCEN;

    adc_pin_to_analog(GPIOA, PIN_POT);
    adc_pin_to_analog(GPIOA, PIN_LIGHT);
    adc_pin_to_analog(GPIOA, PIN_TEMP);
    adc_pin_to_analog(GPIOC, PIN_PIEZO);
}

static void adc_dma_init(void)
{
    RCC->AHB1ENR |= RCC_AHB1ENR_DMA2EN;

    /* A stream must be disabled before it can be reconfigured, and hardware
     * takes a few cycles to actually drop EN, so the write is followed by a
     * wait rather than trusted blindly.                                    */
    DMA2_Stream0->CR &= ~DMA_SxCR_EN;
    while ((DMA2_Stream0->CR & DMA_SxCR_EN) != 0U)
    {
        /* wait for the stream to stop */
    }

    /* Clear every pending flag of stream 0, otherwise a stale flag fires the
     * interrupt immediately after enabling it.                             */
    DMA2->LIFCR = DMA_LIFCR_CTCIF0 | DMA_LIFCR_CHTIF0 | DMA_LIFCR_CTEIF0
                | DMA_LIFCR_CDMEIF0 | DMA_LIFCR_CFEIF0;

    DMA2_Stream0->PAR  = (uint32_t)&ADC1->DR;
    DMA2_Stream0->M0AR = (uint32_t)&adc_buf[0];
    DMA2_Stream0->NDTR = (uint32_t)ADC_BUF_LEN;

    /* Channel 0 of stream 0 is wired to ADC1; no other pairing works.
     * PSIZE/MSIZE = 16 bit because ADC_DR holds a 12-bit right aligned value.
     * MINC walks through the buffer, PINC stays off because DR never moves.
     * CIRC restarts automatically at the end, so sampling never stops.
     * HTIE and TCIE give one interrupt per half buffer.                    */
    DMA2_Stream0->CR = (0U << DMA_SxCR_CHSEL_Pos)
                     | DMA_SxCR_MINC
                     | (1U << DMA_SxCR_PSIZE_Pos)   /* 16-bit periph */
                     | (1U << DMA_SxCR_MSIZE_Pos)   /* 16-bit memory */
                     | DMA_SxCR_CIRC
                     | DMA_SxCR_HTIE
                     | DMA_SxCR_TCIE;               /* DIR = 00: periph->mem */

    DMA2_Stream0->FCR &= ~DMA_SxFCR_DMDIS;          /* direct mode, no FIFO  */

    NVIC_EnableIRQ(DMA2_Stream0_IRQn);

    DMA2_Stream0->CR |= DMA_SxCR_EN;
}

static void adc_periph_init(void)
{
    RCC->APB2ENR |= RCC_APB2ENR_ADC1EN;

    /* ADCCLK = PCLK2 / 2 = 8 MHz, comfortably under the 36 MHz maximum. */
    ADC->CCR &= ~ADC_CCR_ADCPRE;

    ADC1->CR1 = 0U;
    ADC1->CR2 = 0U;

    /* Scan mode is what makes the ADC walk the whole sequence on one trigger
     * instead of converting only the first channel.                        */
    ADC1->CR1 |= ADC_CR1_SCAN;

    /* Sample time per channel. Channels 10..18 live in SMPR1, 0..9 in SMPR2. */
    ADC1->SMPR1 |= (ADC_SMP_480CYCLES << ((ADC_CH_PIEZO - 10U) * 3U));
    ADC1->SMPR2 |= (ADC_SMP_480CYCLES << (ADC_CH_POT   * 3U));
    ADC1->SMPR2 |= (ADC_SMP_480CYCLES << (ADC_CH_LIGHT * 3U));
    ADC1->SMPR2 |= (ADC_SMP_480CYCLES << (ADC_CH_TEMP  * 3U));

    /* L = number of conversions minus one, so 3 means a four-channel
     * sequence.                                                            */
    ADC1->SQR1 = ((uint32_t)(DRV_ADC_CHANNELS - 1U) << ADC_SQR1_L_Pos);

    /* Sequence order defines the interleaving seen by the Application:
     * SQ1 fills index 0 of a sample set, SQ2 index 1, and so on.          */
    ADC1->SQR3 = (ADC_CH_PIEZO << ADC_SQR3_SQ1_Pos)
               | (ADC_CH_POT   << ADC_SQR3_SQ2_Pos)
               | (ADC_CH_LIGHT << ADC_SQR3_SQ3_Pos)
               | (ADC_CH_TEMP  << ADC_SQR3_SQ4_Pos);

    /* EXTEN = 01 triggers on the rising edge of the selected source.
     * DDS keeps DMA requests coming after the first sequence; without it the
     * transfer stops after one round and the buffer never fills again.     */
    ADC1->CR2 |= (ADC_EXTSEL_TIM2_TRGO << ADC_CR2_EXTSEL_Pos)
               | (1U << ADC_CR2_EXTEN_Pos)
               | ADC_CR2_DMA
               | ADC_CR2_DDS;

    ADC1->CR2 |= ADC_CR2_ADON;   /* power up; conversions await the trigger */
}

static void adc_timer_init(void)
{
    RCC->APB1ENR |= RCC_APB1ENR_TIM2EN;

    TIM2->CR1 = 0U;
    TIM2->PSC = TIM2_PRESCALER;
    TIM2->ARR = TIM2_RELOAD;
    TIM2->CNT = 0U;

    /* MMS = 010 exports the update event as TRGO. This is the internal wire
     * that reaches the ADC; no pin and no interrupt are involved.          */
    TIM2->CR2 &= ~TIM_CR2_MMS;
    TIM2->CR2 |= TIM_CR2_MMS_1;

    TIM2->EGR = TIM_EGR_UG;      /* load PSC and ARR immediately            */
    TIM2->SR  = 0U;

    TIM2->CR1 |= TIM_CR1_CEN;    /* from here on, sampling runs by itself   */
}

/* ------------------------------------------------------------------------- */
/* Public API                                                                 */
/* ------------------------------------------------------------------------- */

void drv_adc_init(void)
{
    adc_gpio_init();
    adc_dma_init();
    adc_periph_init();
    adc_timer_init();   /* started last: nothing converts until TIM2 runs */
}

bool drv_adc_get_block(drv_adc_block_t *block)
{
    bool available = false;

    if ((block != NULL) && block_ready)
    {
        const uint16_t offset = block_is_upper
                              ? (uint16_t)(DRV_ADC_BLOCK_SETS * DRV_ADC_CHANNELS)
                              : (uint16_t)0U;

        /* Cast away volatile for the read-only view handed to the caller:
         * DMA does not touch this half while the other one is being filled. */
        block->samples   = (const uint16_t *)&adc_buf[offset];
        block->set_count = DRV_ADC_BLOCK_SETS;

        /* The ISR timestamps the moment the block completed, which is the
         * time of its LAST sample set. Walking back over the remaining sets
         * gives the timestamp of set 0, the reference the knock analyser
         * needs to convert a sample index into an absolute time.          */
        block->t_first_us = block_end_us
                          - ((uint32_t)(DRV_ADC_BLOCK_SETS - 1U) * DRV_ADC_PERIOD_US);

        block_ready = false;
        available   = true;
    }

    return available;
}

uint16_t drv_adc_get_pot(void)
{
    return last_pot;
}

uint16_t drv_adc_get_light(void)
{
    return last_light;
}

bool drv_adc_take_overrun(void)
{
    const bool had = overrun;

    overrun = false;

    return had;
}

/* ------------------------------------------------------------------------- */
/* Interrupt Service Routine                                                  */
/* ------------------------------------------------------------------------- */

/**
 * @brief DMA2 Stream0 interrupt: one half of the buffer is full.
 *
 * The ISR only records which half is ready and when it completed. Peak
 * detection stays in the main loop, where it can take as long as it needs
 * without delaying anything else.
 */
void DMA2_Stream0_IRQHandler(void)
{
    const uint32_t status = DMA2->LISR;
    bool           done   = false;

    if ((status & DMA_LISR_HTIF0) != 0U)
    {
        DMA2->LIFCR    = DMA_LIFCR_CHTIF0;
        block_is_upper = false;      /* lower half is the completed one */
        done           = true;
    }

    if ((status & DMA_LISR_TCIF0) != 0U)
    {
        DMA2->LIFCR    = DMA_LIFCR_CTCIF0;
        block_is_upper = true;       /* upper half is the completed one */
        done           = true;
    }

    if (done)
    {
        /* Still set means the main loop never collected the previous block,
         * so its data has just been overwritten. Latch it instead of hiding
         * it: lost samples mean lost knocks.                              */
        if (block_ready)
        {
            overrun = true;
        }

        block_end_us = drv_timer_now_us();

        /* Cache the slow channels from the last set of this block so the
         * Application can read them without walking the buffer.          */
        {
            const uint16_t base = block_is_upper
                                ? (uint16_t)(DRV_ADC_BLOCK_SETS * DRV_ADC_CHANNELS)
                                : (uint16_t)0U;
            const uint16_t last = (uint16_t)(base
                                + ((DRV_ADC_BLOCK_SETS - 1U) * DRV_ADC_CHANNELS));

            last_pot   = adc_buf[last + DRV_ADC_IDX_POT];
            last_light = adc_buf[last + DRV_ADC_IDX_LIGHT];
        }

        block_ready = true;
    }
}
