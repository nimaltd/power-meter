/**
 * @file        test_pm.c
 * @brief       Host unit tests for pm, on mains and sensors of their own.
 *
 * @author      Nima Askari (NimaLTD)
 * @website     https://nimaltd.com
 * @email       nima.askari@gmail.com
 * @github      https://www.github.com/nimaltd
 *
 * @copyright   (c) 2026 Nima Askari (NimaLTD)
 *              SPDX-License-Identifier: Apache-2.0
 *              See LICENSE.md in the project root for the full license text.
 *
 * @note        The model gives a mains voltage and a load's current, sends both
 *              through sensors with faults of their own, and converts them as an
 *              ADC does: at each period of the timer the library set up, voltage
 *              and then current, through a DMA that goes round and round in the
 *              handle whether the library keeps up or not. Results are held
 *              against what the mains and the load were set to.
 */

/*
 * ****************************************************************************************************
 * Includes
 * ****************************************************************************************************
*/

#include <math.h>
#include <setjmp.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "osal.h"
#include "pm.h"
#include "unity.h"
#include "main.h"

/*
 * ****************************************************************************************************
 * Macros
 * ****************************************************************************************************
*/

#define PI                  3.14159265358979323846

/* The timer's clock. */
#define MHZ                 84U

/* What a calibration comes to, a 325 V and 141 A peak in about 1800 counts. */
#define VOLTS_A_COUNT       0.18
#define AMPS_A_COUNT        0.075

/* Every argument that is a pointer, each tried with a NULL. */
#define NULL_CALLS          7

/* 1 Wh, in what wh_part is in. */
#define WH                  (3600.0 * 1000.0 * 4000.0)

#if defined(STUB_GPDMA)
#define ITEM                2U
#define COUNTER             CBR1
#else
#define ITEM                1U
#define COUNTER             CNDTR
#endif

/*
 * ****************************************************************************************************
 * Types
 * ****************************************************************************************************
*/

/*****************************************************************************************************/
/**
 * @brief The current a load draws from a sine.
 */
typedef enum
{
    LOAD_LINEAR = 1, /**< A sine as well, behind the voltage by angle.      */
    LOAD_DIMMER = 2, /**< A resistor on for the second half of a half wave. */

} load_t;

/*****************************************************************************************************/
/**
 * @brief The mains, the load and the sensors.
 */
typedef struct
{
    double volts;       /**< Rms.                                                  */
    double hertz;       /**< Its frequency.                                        */
    double third;       /**< Its third harmonic, as a part of it.                  */
    double amps;        /**< Rms of the load, on all the time for the dimmer.      */
    double angle;       /**< Degrees the current is behind.                        */
    load_t load;        /**< Its kind.                                             */
    double sensor;      /**< Degrees the current sensor is ahead.                  */
    bool   reversed;    /**< The current sensor is on backwards.                   */
    double leak;        /**< Counts of current for each count of voltage,          */
    double leak_angle;  /**< and the degrees it is ahead.                          */
    double noise;       /**< Rms, in counts, on each channel by itself.            */
    double center;      /**< The count for 0 V and 0 A.                            */
    double counts;      /**< How many times more counts than in 12 bits.           */
    double adc_max;     /**< The highest reading.                                  */

} mains_t;

/*
 * ****************************************************************************************************
 * Variables
 * ****************************************************************************************************
*/

static mains_t mains;
static pm_t    pm;

/* The ADC, its DMA and its timer. */
static ADC_HandleTypeDef   hadc;
static DMA_HandleTypeDef   hdma;
#if defined(STUB_GPDMA)
static DMA_QListTypeDef    list;
static DMA_NodeTypeDef     node;
#endif
static DMA_Channel_TypeDef channel;
static TIM_HandleTypeDef   htim;
static TIM_TypeDef         tim;
static uint16_t            *ring;
static uint32_t            ring_len;
static uint32_t            ring_at;
static bool                adc_on;
static bool                adc_live;
static bool                tim_on;
static uint32_t            adc_starts;
static HAL_StatusTypeDef   adc_answer;
static HAL_StatusTypeDef   tim_answer;

/* Time, and the next value the ADC gives. */
static uint64_t now_us;
static uint64_t next_us;
static double   cycle;
static bool     is_current;
static uint32_t current_count;
static uint32_t noise_seed;

/* osal_pause(): with an RTOS it sleeps a tick. */
static bool     bare;
static uint32_t pauses;

/* assert_param() */
static jmp_buf  assert_jump;
static bool     assert_expected;
static uint32_t asserts;

/*
 * ****************************************************************************************************
 * Model
 * ****************************************************************************************************
*/

/*****************************************************************************************************/
/**
 * @brief assert_param() found a NULL. Back to the test that sent it.
 */
void assert_failed(uint8_t *file, uint32_t line)
{
    (void)file;
    (void)line;

    TEST_ASSERT_TRUE_MESSAGE(assert_expected, "assert_param() failed");
    asserts++;
    longjmp(assert_jump, 1);
}

/*****************************************************************************************************/
/**
 * @brief Noise with the rms asked for, the sum of 12 dice.
 */
static double noise(void)
{
    static double table[4096];
    static bool   made = false;
    uint32_t      i;
    uint32_t      j;

    /* Thrown once, and then picked from, for speed. */
    for (i = 0U; !made && (i < 4096U); i++)
    {
        table[i] = -6.0;
        for (j = 0U; j < 12U; j++)
        {
            noise_seed = (noise_seed * 1664525U) + 1013904223U;
            table[i] += (double)(noise_seed >> 8U) / 16777216.0;
        }
    }

    made       = true;
    noise_seed = (noise_seed * 1664525U) + 1013904223U;

    return table[noise_seed >> 20U] * mains.noise;
}

/*****************************************************************************************************/
/**
 * @brief What the ADC makes of a value in counts.
 */
static uint32_t convert(double counts)
{
    counts = floor((counts * mains.counts) + mains.center + noise() + 0.5);

    return (uint32_t)fmin(fmax(counts, 0.0), mains.adc_max);
}

/*****************************************************************************************************/
/**
 * @brief One value of the ADC. Both channels are of the same moment.
 */
static void sample(void)
{
    double   angle = 2.0 * PI * cycle;
    double   delay = (mains.sensor - mains.angle) * PI / 180.0;
    double   half  = fmod(cycle, 0.5);
    double   v;
    double   i;
    double   leak;
    uint32_t count = current_count;

    if (!is_current)
    {
        adc_live = adc_on && tim_on && ((tim.CR2 & TIM_CR2_MMS) == TIM_TRGO_UPDATE);

        v = mains.volts * sqrt(2.0) * sin(angle);
        if (mains.third != 0.0)
        {
            v += mains.volts * sqrt(2.0) * mains.third * sin(3.0 * angle);
        }
        i = mains.amps * sqrt(2.0) * sin(angle + delay);
        if ((mains.load == LOAD_DIMMER) && (half < 0.25))
        {
            i = 0.0;
        }

        v /= VOLTS_A_COUNT;
        i /= mains.reversed ? -AMPS_A_COUNT : AMPS_A_COUNT;

        leak = sin(angle + (mains.leak_angle * PI / 180.0)) * sqrt(2.0) * mains.leak * mains.volts;

        count         = convert(v);
        current_count = convert(i + (leak / VOLTS_A_COUNT));

        /* The next pair is a period of the timer later. */
        cycle += mains.hertz * ((tim.PSC + 1.0) * (tim.ARR + 1.0) / MHZ) * 1e-6;
    }

    if (adc_live)
    {
        ring[ring_at]   = (uint16_t)count;
        ring_at         = (ring_at + 1U) % ring_len;
        channel.COUNTER = (ring_len - ring_at) * ITEM;
    }

    is_current = !is_current;
    next_us += is_current ? 2U : ((((tim.PSC + 1U) * (tim.ARR + 1U)) / MHZ) - 2U);
}

/*****************************************************************************************************/
/**
 * @brief Let time pass, and the ADC work.
 */
static void advance(uint32_t us)
{
    uint64_t until = now_us + us;

    while (next_us <= until)
    {
        now_us = next_us;
        sample();
    }

    now_us = until;
}

uint32_t HAL_GetTick(void)
{
    /* Bare metal, each question takes the CPU a while. */
    if (bare)
    {
        advance(20U);
    }

    return (uint32_t)(now_us / 1000U);
}

void osal_pause(void)
{
    pauses++;
    if (!bare)
    {
        advance(1000U);
    }
}

HAL_StatusTypeDef HAL_ADC_Start_DMA(ADC_HandleTypeDef *hadc_, uint32_t *pData, uint32_t Length)
{
    TEST_ASSERT_EQUAL_PTR(&hadc, hadc_);
    TEST_ASSERT_FALSE_MESSAGE(adc_on, "the HAL refuses to start an ADC that runs");

    adc_starts++;
    if (adc_answer == HAL_OK)
    {
        ring            = (uint16_t *)pData;
        ring_len        = Length;
        ring_at         = 0U;
        channel.COUNTER = Length * ITEM;
        adc_on          = true;
        adc_live        = false;
    }

    return adc_answer;
}

HAL_StatusTypeDef HAL_ADC_Stop_DMA(ADC_HandleTypeDef *hadc_)
{
    TEST_ASSERT_EQUAL_PTR(&hadc, hadc_);
    adc_on   = false;
    adc_live = false;

    return HAL_OK;
}

HAL_StatusTypeDef HAL_TIM_Base_Start(TIM_HandleTypeDef *htim_)
{
    TEST_ASSERT_EQUAL_PTR(&htim, htim_);

    /* From here on it counts by the prescaler it was given. */
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(TIM_EGR_UG, tim.EGR, "no update after the prescaler");
    tim_on = (tim_answer == HAL_OK);

    return tim_answer;
}

/*
 * ****************************************************************************************************
 * Helpers
 * ****************************************************************************************************
*/

/*****************************************************************************************************/
/**
 * @brief Set the meter up on the mains as they are.
 */
static void start(void)
{
    TEST_ASSERT_EQUAL(PM_ERR_NONE, pm_init(&pm, &hadc, &htim, MHZ));
}

/*****************************************************************************************************/
/**
 * @brief Let seconds go by, asking every ms, and be left with a new result of the last.
 */
static void seconds(uint32_t count)
{
    pm_err_t err;

    while (count > 0U)
    {
        advance(1000U);
        err = pm_read_nb(&pm);
        if (err == PM_ERR_NONE)
        {
            count--;

            /* Always true of a load, and noise must not make it look otherwise. */
            TEST_ASSERT_LESS_OR_EQUAL(pm.data.apparent, (uint32_t)labs(pm.data.power));
            TEST_ASSERT_INT32_WITHIN(1000, 0, pm.data.pf);
        }
        else
        {
            TEST_ASSERT_EQUAL(PM_ERR_BUSY, err);
        }
    }
}

/*****************************************************************************************************/
/**
 * @brief Change the load, and measure a second that is all of it.
 */
static void load(double amps, double angle)
{
    mains.amps  = amps;
    mains.angle = angle;
    seconds(2U);
}

/*****************************************************************************************************/
/**
 * @brief Set up and calibrated, with 230 V and a heater of 10 A.
 */
static void start_calibrated(void)
{
    double amps  = mains.amps;
    double angle = mains.angle;

    start();
    load(0.0, 0.0);
    TEST_ASSERT_EQUAL(PM_ERR_NONE, pm_zero(&pm));
    load(10.0, 0.0);
    TEST_ASSERT_EQUAL(PM_ERR_NONE, pm_calibrate(&pm, (uint32_t)lround(mains.volts * 1000.0), 10000U));
    load(amps, angle);
}

/*****************************************************************************************************/
/**
 * @brief Hold a result against the truth, within so many parts of a thousand of full.
 */
static void check(const char *what, double truth, double got, double thousandths, double full)
{
    if (fabs(truth - got) > ((thousandths * full) / 1000.0))
    {
        printf("%s: %f, not %f\n", what, got, truth);
        TEST_FAIL_MESSAGE(what);
    }
}

/*****************************************************************************************************/
/**
 * @brief Hold every result against what the mains and the load are set to.
 */
static void check_all(double thousandths)
{
    double full  = mains.volts * mains.amps * 1000.0;
    double angle = mains.angle * PI / 180.0;

    check("voltage", mains.volts * 1000.0, pm.data.voltage, thousandths, mains.volts * 1000.0);
    check("current", mains.amps * 1000.0, pm.data.current, thousandths, mains.amps * 1000.0);
    check("power", full * cos(angle), pm.data.power, thousandths, full);
    check("apparent", full, pm.data.apparent, thousandths, full);
    check("reactive", full * sin(angle), pm.data.reactive, thousandths, full);
    check("pf", 1000.0 * cos(angle), pm.data.pf, thousandths + 0.5, 1000.0);
    check("frequency", mains.hertz * 100.0, pm.data.frequency, 1.0, 1000.0);
}

/*
 * ****************************************************************************************************
 * Setup
 * ****************************************************************************************************
*/

void setUp(void)
{
    mains.volts      = 230.0;
    mains.hertz      = 50.0;
    mains.third      = 0.0;
    mains.amps       = 5.0;
    mains.angle      = 0.0;
    mains.load       = LOAD_LINEAR;
    mains.sensor     = 0.0;
    mains.reversed   = false;
    mains.leak       = 0.0;
    mains.leak_angle = 0.0;
    mains.noise      = 0.5;
    mains.center     = 2048.0;
    mains.counts     = 1.0;
    mains.adc_max    = 4095.0;

    /* A handle on the stack holds anything before pm_init(). */
    (void)memset(&pm, 0xA5, sizeof(pm));
    (void)memset(&tim, 0, sizeof(tim));
    (void)memset(&hdma, 0, sizeof(hdma));

    /* What CubeMX leaves in the timer, some of it to stay. */
    tim.CR2 = TIM_CR2_MMS | 0x80U;
    tim.PSC = 0U;
    tim.ARR = 0xFFFFU;

    htim.Instance   = &tim;
    hadc.DMA_Handle = &hdma;
    hdma.Instance   = &channel;
#if defined(STUB_GPDMA)
    hdma.Mode            = DMA_LINKEDLIST_CIRCULAR;
    hdma.LinkedListQueue = &list;
    list.Head            = &node;

    node.LinkRegisters[NODE_CTR1_DEFAULT_OFFSET] =
        DMA_SRC_DATAWIDTH_HALFWORD | DMA_DEST_DATAWIDTH_HALFWORD | DMA_DINC_INCREMENTED;
    node.LinkRegisters[NODE_CTR2_DEFAULT_OFFSET] = DMA_PERIPH_TO_MEMORY;
#else
    hdma.Init.Mode                = DMA_CIRCULAR;
    hdma.Init.Direction           = DMA_PERIPH_TO_MEMORY;
    hdma.Init.MemInc              = DMA_MINC_ENABLE;
    hdma.Init.PeriphDataAlignment = DMA_PDATAALIGN_HALFWORD;
    hdma.Init.MemDataAlignment    = DMA_MDATAALIGN_HALFWORD;
#endif

    adc_on          = false;
    adc_live        = false;
    tim_on          = false;
    adc_starts      = 0U;
    adc_answer      = HAL_OK;
    tim_answer      = HAL_OK;
    now_us          = 5000U;
    next_us         = 5100U;
    cycle           = 0.3;
    is_current      = false;
    noise_seed      = 1U;
    bare            = false;
    pauses          = 0U;
    assert_expected = false;
    asserts         = 0U;
}

void tearDown(void)
{
}

/*
 * ****************************************************************************************************
 * Tests
 * ****************************************************************************************************
*/

static void test_a_heater(void)
{
    start_calibrated();
    check_all(1.0);
    TEST_ASSERT_EQUAL(PM_ERR_NONE, pm.data.result);
}

static void test_init_sets_the_timer_to_4_khz(void)
{
    start();
    TEST_ASSERT_EQUAL_UINT32(MHZ - 1U, tim.PSC);
    TEST_ASSERT_EQUAL_UINT32(249U, tim.ARR);
    TEST_ASSERT_EQUAL_HEX32(TIM_TRGO_UPDATE | 0x80U, tim.CR2);
    TEST_ASSERT_TRUE(tim_on);
    TEST_ASSERT_TRUE(adc_on);
    TEST_ASSERT_EQUAL_UINT32(2U * PM_RING, ring_len);
    TEST_ASSERT_EQUAL(PM_ERR_BUSY, pm.data.result);
}

static void test_motors_and_capacitors(void)
{
    static const double angles[] = { 30.0, 60.0, 89.0, -30.0, -60.0, -89.0, 5.0 };
    uint32_t            i;

    start_calibrated();
    for (i = 0U; i < (sizeof(angles) / sizeof(angles[0])); i++)
    {
        load(8.0, angles[i]);
        check_all(1.0);
    }
}

static void test_every_mains_frequency(void)
{
    static const double hertz[] = { 45.0, 49.87, 50.0, 50.03, 55.5, 59.94, 60.0, 65.0 };
    uint32_t            i;

    for (i = 0U; i < (sizeof(hertz) / sizeof(hertz[0])); i++)
    {
        setUp();
        mains.noise = 0.1;
        mains.hertz = hertz[i];
        mains.angle = 45.0;
        start_calibrated();
        check_all(1.0);

        /* To the last digit, which is finer than one sample in a second. */
        TEST_ASSERT_EQUAL_UINT32((uint32_t)lround(hertz[i] * 100.0), pm.data.frequency);
    }

    /* Calibrated at 65 Hz, and then at the ends of what counts as mains. */
    mains.hertz = 40.5;
    load(5.0, 45.0);
    check_all(1.0);
    mains.hertz = 69.5;
    load(5.0, 45.0);
    check_all(1.0);
}

static void test_the_sensors_angle_is_calibrated_away(void)
{
    /* An SCT-013-000 is some 4 degrees ahead, which is 12 % of a motor's power. */
    mains.sensor = 4.0;
    mains.angle  = 60.0;
    start_calibrated();
    check_all(1.0);

    load(8.0, -45.0);
    check_all(1.0);

    setUp();
    mains.sensor = -20.0;
    mains.angle  = 60.0;
    start_calibrated();
    check_all(1.0);
}

static void test_a_sensor_on_backwards(void)
{
    mains.reversed = true;
    mains.sensor   = 4.0;
    mains.angle    = 60.0;
    start_calibrated();
    check_all(1.0);
}

static void test_power_that_flows_back(void)
{
    start_calibrated();

    /* A solar inverter: the current is half a cycle off. */
    load(20.0, 180.0);
    check_all(1.0);
    TEST_ASSERT_LESS_THAN(0, pm.data.power);
    TEST_ASSERT_LESS_THAN(-995, pm.data.pf);

    /* 4600 W, so 128 Wh in 100 s. The meter goes back, and on below 0. */
    pm.data.wh      = 100;
    pm.priv.wh_part = 0;
    seconds(100U);
    TEST_ASSERT_INT32_WITHIN(1, 100 - 128, pm.data.wh);
}

static void test_a_dimmer(void)
{
    double full = 230.0 * 10.0 * 1000.0;

    /* Off the grid of the samples, or the edge would always fall on the same. */
    mains.hertz = 50.3;
    start_calibrated();
    mains.load = LOAD_DIMMER;
    load(10.0, 0.0);

    /* On for half of the time: half of the power, and of the squares. */
    check("power", full / 2.0, pm.data.power, 5.0, full);
    check("current", 10000.0 / sqrt(2.0), pm.data.current, 5.0, 10000.0);
    check("apparent", full / sqrt(2.0), pm.data.apparent, 5.0, full);
    check("pf", 1000.0 / sqrt(2.0), pm.data.pf, 5.0, 1000.0);

    /* Its fundamental is behind, by the textbook. */
    check("reactive", full / PI, pm.data.reactive, 5.0, full);
}

static void test_a_voltage_that_is_no_sine(void)
{
    mains.third = 0.05;
    start();
    load(10.0, 0.0);
    TEST_ASSERT_EQUAL(PM_ERR_NONE, pm_calibrate(&pm, 230000U, 10000U));
    load(3.0, 0.0);
    check("frequency", 5000.0, pm.data.frequency, 1.0, 1000.0);
    check("voltage", 230000.0, pm.data.voltage, 1.0, 230000.0);
}

static void test_a_noisy_voltage_makes_no_cycles(void)
{
    /* 20 counts of noise, on a voltage of 200 counts rms, go through the center
       several times at each crossing. One more cycle would be 50 more here. */
    mains.volts = 36.0;
    mains.noise = 20.0;
    start();
    seconds(5U);
    TEST_ASSERT_UINT32_WITHIN(5U, 5000U, pm.data.frequency);
}

static void test_a_small_load(void)
{
    /* 4.6 W in a meter for 23 kW: 0.27 of a count rms, in 0.5 of noise. */
    start_calibrated();
    load(0.02, 0.0);
    TEST_ASSERT_INT32_WITHIN(700, 4600, pm.data.power);

    /* And it adds up as the power it is, however much was counted before: a whole
       one is there after 13 minutes. */
    pm.data.wh      = 2000000000;
    pm.priv.wh_part = 0;
    seconds(300U);
    TEST_ASSERT_EQUAL_INT32(2000000000, pm.data.wh);
    check("0.38 Wh", 0.3833, (double)pm.priv.wh_part / WH, 20.0, 0.3833);
}

static void test_nothing_switched_on(void)
{
    uint32_t i;

    /* A board where the voltage leaks into the current: 16 W and 16 VAR of nothing. */
    mains.leak       = 0.0014;
    mains.leak_angle = 45.0;
    start();
    TEST_ASSERT_EQUAL(PM_ERR_BUSY, pm.data.result);
    load(0.0, 0.0);
    TEST_ASSERT_EQUAL(PM_ERR_NONE, pm_zero(&pm));
    load(10.0, 0.0);
    TEST_ASSERT_EQUAL(PM_ERR_NONE, pm_calibrate(&pm, 230000U, 10000U));

    load(0.0, 0.0);
    TEST_ASSERT_INT32_WITHIN(700, 0, pm.data.power);
    TEST_ASSERT_INT32_WITHIN(700, 0, pm.data.reactive);

    /* What the noise left in the one second of pm_zero(): under half a watt, in a
       meter for 23 kW. */
    pm.data.wh        = 0;
    pm.data.varh      = 0;
    pm.priv.wh_part   = 0;
    pm.priv.varh_part = 0;
    for (i = 0U; i < 300U; i++)
    {
        seconds(1U);
        TEST_ASSERT_LESS_THAN(20U, pm.data.current);
    }
    TEST_ASSERT_EQUAL_INT32(0, pm.data.wh);
    TEST_ASSERT_EQUAL_INT32(0, pm.data.varh);
    check("0 Wh", 0.0, (double)pm.priv.wh_part / WH, 40.0, 1.0);
    check("0 VARh", 0.0, (double)pm.priv.varh_part / WH, 40.0, 1.0);

    /* Without pm_zero() it is there. */
    pm.cal.zero_active   = 0;
    pm.cal.zero_reactive = 0;
    seconds(1U);
    TEST_ASSERT_GREATER_THAN(14000, pm.data.power);
    TEST_ASSERT_LESS_THAN(-14000, pm.data.reactive);
}

static void test_the_zero_is_out_of_every_load(void)
{
    mains.leak  = 0.01;
    mains.noise = 3.0;
    start_calibrated();
    load(0.5, 60.0);
    check("power", 57500.0, pm.data.power, 30.0, 115000.0);
    check("reactive", 99593.0, pm.data.reactive, 30.0, 115000.0);
    check("current", 500.0, pm.data.current, 30.0, 500.0);

    /* Against the voltage as well, where the leak takes some of it away. */
    load(5.0, 180.0);
    check_all(5.0);
    load(5.0, -90.0);
    check_all(5.0);

    /* Out of the calibration as well: a leak a quarter of a cycle off looks like
       an angle of the sensors, and one of 5.5 degrees here. */
    setUp();
    mains.leak       = 0.01;
    mains.leak_angle = 60.0;
    mains.sensor     = -10.0;
    mains.angle      = 60.0;
    start_calibrated();
    check_all(3.0);
}

static void test_energy(void)
{
    /* 6 kVA at 30 degrees for 5 minutes. */
    mains.volts = 200.0;
    start_calibrated();
    load(30.0, 30.0);

    pm.data.wh        = 0;
    pm.data.vah       = 0;
    pm.data.varh      = 0;
    pm.priv.wh_part   = 0;
    pm.priv.vah_part  = 0;
    pm.priv.varh_part = 0;
    seconds(300U);
    TEST_ASSERT_INT32_WITHIN(1, 500, pm.data.vah);
    TEST_ASSERT_INT32_WITHIN(1, 433, pm.data.wh);
    TEST_ASSERT_INT32_WITHIN(1, 250, pm.data.varh);
}

static void test_no_pair_is_missed_or_taken_twice(void)
{
    uint32_t taken = 0U;
    uint32_t i;

    start();
    seconds(1U);

    /* However the loop comes back, up to 100 ms apart. */
    for (i = 0U; i < 2000U; i++)
    {
        taken += (pm.priv.next <= (ring_at / 2U)) ? 0U : 1U;
        advance(((i * 7919U) % 100000U) + 1U);
        TEST_ASSERT_NOT_EQUAL(PM_ERR_LATE, pm_read_nb(&pm));
        TEST_ASSERT_EQUAL_UINT32(ring_at / 2U, pm.priv.next);
        if (pm.data.result == PM_ERR_NONE)
        {
            TEST_ASSERT_UINT32_WITHIN(1U, 5000U, pm.data.frequency);
        }
    }
    TEST_ASSERT_EQUAL_UINT32(0U, taken);
    TEST_ASSERT_EQUAL_UINT32(0U, pm.data.late);
}

static void test_the_counter_at_the_end_of_the_ring(void)
{
    start();
    seconds(1U);
    while (ring_at != 0U)
    {
        advance(1U);
    }

    /* Some DMAs show 0 for a moment here, before they start over from the top. */
    channel.COUNTER = 0U;
    TEST_ASSERT_EQUAL(PM_ERR_BUSY, pm_read_nb(&pm));
    TEST_ASSERT_EQUAL_UINT16(0U, pm.priv.next);
}

static void test_half_a_pair_is_left(void)
{
    uint16_t next;

    start();
    seconds(1U);
    next = pm.priv.next;

    /* The voltage is in, the current is 1 us away. */
    advance((uint32_t)(next_us - now_us) + 1U);
    TEST_ASSERT_TRUE(is_current);
    TEST_ASSERT_EQUAL(PM_ERR_BUSY, pm_read_nb(&pm));
    TEST_ASSERT_EQUAL_UINT16(next, pm.priv.next);

    advance(1U);
    TEST_ASSERT_EQUAL(PM_ERR_BUSY, pm_read_nb(&pm));
    TEST_ASSERT_EQUAL_UINT16((next + 1U) % PM_RING, pm.priv.next);
}

static void test_every_100_ms_is_enough(void)
{
    uint32_t results = 0U;
    uint32_t i;
    pm_err_t err;

    start_calibrated();
    for (i = 0U; i < 200U; i++)
    {
        advance(100000U);
        err = pm_read_nb(&pm);
        TEST_ASSERT_TRUE((err == PM_ERR_NONE) || (err == PM_ERR_BUSY));
        if (err == PM_ERR_NONE)
        {
            results++;
            check_all(1.0);
        }
    }
    TEST_ASSERT_UINT32_WITHIN(1U, 20U, results);
    TEST_ASSERT_EQUAL_UINT32(0U, pm.data.late);
}

static void test_a_late_loop(void)
{
    uint32_t voltage;

    start_calibrated();
    voltage = pm.data.voltage;

    advance(500000U);
    TEST_ASSERT_EQUAL(PM_ERR_LATE, pm_read_nb(&pm));
    TEST_ASSERT_EQUAL(PM_ERR_LATE, pm.data.result);
    TEST_ASSERT_EQUAL_UINT32(1U, pm.data.late);
    TEST_ASSERT_EQUAL_UINT32(voltage, pm.data.voltage);

    /* Said once. The next second is whole, and right. */
    seconds(1U);
    check_all(1.0);
    TEST_ASSERT_EQUAL_UINT32(1U, pm.data.late);

    advance(102000U);
    TEST_ASSERT_EQUAL(PM_ERR_LATE, pm_read_nb(&pm));
    TEST_ASSERT_EQUAL_UINT32(2U, pm.data.late);

    /* Once round exactly, and nothing looks new. It is no result all the same. */
    seconds(1U);
    advance(110000U);
    TEST_ASSERT_EQUAL(PM_ERR_NO_SAMPLES, pm_read_nb(&pm));
    seconds(1U);
    check_all(1.0);
}

static void test_late_in_the_first_second(void)
{
    uint32_t i;

    start();
    advance(500000U);
    TEST_ASSERT_EQUAL(PM_ERR_LATE, pm_read_nb(&pm));

    /* The first second only finds the center, and shows and counts nothing. */
    for (i = 0U; i < 1030U; i++)
    {
        advance(1000U);
        TEST_ASSERT_EQUAL(PM_ERR_BUSY, pm_read_nb(&pm));
    }
    TEST_ASSERT_NOT_EQUAL(0, pm.priv.level);
    TEST_ASSERT_EQUAL_UINT32(0U, pm.data.voltage);
    TEST_ASSERT_TRUE(pm.priv.vah_part == 0);

    seconds(1U);
    TEST_ASSERT_EQUAL_UINT32(5000U, pm.data.frequency);
}

static void test_the_adc_stops(void)
{
    uint32_t i;
    pm_err_t err = PM_ERR_BUSY;

    start_calibrated();

    /* An overrun: the DMA gets nothing from now on. */
    adc_on     = false;
    adc_starts = 0U;
    for (i = 0U; (i < 200U) && (err == PM_ERR_BUSY); i++)
    {
        advance(1000U);
        err = pm_read_nb(&pm);
    }
    TEST_ASSERT_EQUAL(PM_ERR_NO_SAMPLES, err);
    TEST_ASSERT_EQUAL(PM_ERR_NO_SAMPLES, pm.data.result);
    TEST_ASSERT_UINT32_WITHIN(2U, 101U, i);
    TEST_ASSERT_EQUAL_UINT32(1U, adc_starts);
    TEST_ASSERT_TRUE(adc_on);

    /* Started again by itself. */
    seconds(1U);
    check_all(1.0);
}

static void test_the_timer_is_stopped_for_a_while(void)
{
    uint32_t i;
    uint32_t errors = 0U;
    int32_t  wh;

    start_calibrated();
    wh     = pm.data.wh;
    tim_on = false;
    for (i = 0U; i < 1000U; i++)
    {
        advance(1000U);
        if (pm_read_nb(&pm) == PM_ERR_NO_SAMPLES)
        {
            errors++;
        }
    }
    TEST_ASSERT_UINT32_WITHIN(1U, 9U, errors);
    TEST_ASSERT_EQUAL_INT32(wh, pm.data.wh);

    tim_on = true;
    seconds(1U);
    check_all(1.0);
}

static void test_no_mains(void)
{
    uint64_t begin;

    start_calibrated();
    mains.volts = 0.0;
    load(0.0, 0.0);
    seconds(1U);
    TEST_ASSERT_EQUAL_UINT32(0U, pm.data.frequency);
    TEST_ASSERT_LESS_THAN(200U, pm.data.voltage);
    TEST_ASSERT_INT32_WITHIN(5, 0, pm.data.power);
    TEST_ASSERT_EQUAL_INT32(0, pm.data.reactive);

    /* It still gives results, no more than two seconds apart: noise that looks like
       a cycle may start one again. */
    begin = now_us;
    seconds(10U);
    TEST_ASSERT_LESS_THAN(20600000U, (uint32_t)(now_us - begin));

    /* And finds them when they come back. */
    mains.volts = 230.0;
    load(5.0, 30.0);
    seconds(1U);
    check_all(1.0);
}

static void test_the_center_moves(void)
{
    /* The voltage goes, and what holds its center as well. Going to 1048, it stays
       well below the old center, and is then on the new one with no way through. */
    start_calibrated();
    mains.noise  = 0.0;
    mains.volts  = 0.0;
    mains.center = 1048.0;
    seconds(5U);
    TEST_ASSERT_EQUAL_UINT32(0U, pm.data.voltage);
    TEST_ASSERT_EQUAL_UINT32(0U, pm.data.frequency);
}

static void test_no_mains_at_the_start(void)
{
    mains.volts = 0.0;
    mains.noise = 0.0;
    start();
    seconds(2U);
    TEST_ASSERT_EQUAL_UINT32(0U, pm.data.voltage);
    TEST_ASSERT_EQUAL_UINT32(0U, pm.data.frequency);
    TEST_ASSERT_EQUAL_INT32(0, pm.data.power);
    TEST_ASSERT_EQUAL_INT32(0, pm.data.pf);
    TEST_ASSERT_EQUAL(PM_ERR_INVALID, pm_zero(&pm));
    TEST_ASSERT_EQUAL(PM_ERR_INVALID, pm_calibrate(&pm, 230000U, 10000U));
}

static void test_other_frequencies_are_no_mains(void)
{
    mains.hertz = 30.0;
    start();
    seconds(2U);
    TEST_ASSERT_EQUAL_UINT32(0U, pm.data.frequency);
    TEST_ASSERT_UINT32_WITHIN(3U, 1278U, pm.data.voltage);
    TEST_ASSERT_EQUAL(PM_ERR_INVALID, pm_zero(&pm));
    TEST_ASSERT_EQUAL(PM_ERR_INVALID, pm_calibrate(&pm, 230000U, 5000U));

    mains.hertz = 100.0;
    seconds(2U);
    TEST_ASSERT_EQUAL_UINT32(0U, pm.data.frequency);
    TEST_ASSERT_UINT32_WITHIN(3U, 1278U, pm.data.voltage);
}

static void test_before_calibration_in_counts(void)
{
    start();
    seconds(1U);
    TEST_ASSERT_UINT32_WITHIN(1U, 1278U, pm.data.voltage);
    TEST_ASSERT_UINT32_WITHIN(1U, 67U, pm.data.current);
    TEST_ASSERT_INT32_WITHIN(2, 85, pm.data.power);
    TEST_ASSERT_EQUAL_INT32(1000, pm.data.pf);
}

static void test_results_are_rounded(void)
{
    static const double volts[] = { 230.0, 231.0, 232.0, 233.0, 234.0, 235.0 };
    uint32_t            i;

    start();
    pm.cal.v_raw = 1000U;
    pm.cal.i_raw = 1000U;
    for (i = 0U; i < (sizeof(volts) / sizeof(volts[0])); i++)
    {
        mains.volts = volts[i];
        load(volts[i] / 20.0, 0.0);
        TEST_ASSERT_EQUAL_UINT32((uint32_t)lround(pm.priv.raw_voltage / 1000.0), pm.data.voltage);
        TEST_ASSERT_EQUAL_UINT32((uint32_t)lround(pm.priv.raw_current / 1000.0), pm.data.current);
    }
}

static void test_a_restored_calibration(void)
{
    pm_cal_t cal;

    mains.sensor     = 4.0;
    mains.leak       = 0.001;
    mains.leak_angle = 45.0;
    start_calibrated();
    cal = pm.cal;

    adc_on = false;
    tim_on = false;
    start();
    pm.cal = cal;
    load(7.0, 40.0);
    check_all(1.0);
}

static void test_a_blank_calibration(void)
{
    start();
    seconds(1U);

    (void)memset(&pm.cal, 0, sizeof(pm.cal));
    TEST_ASSERT_EQUAL(PM_ERR_INVALID, pm_read_nb(&pm));
    pm.cal.v_raw = 256U;
    TEST_ASSERT_EQUAL(PM_ERR_INVALID, pm_read_nb(&pm));
    pm.cal.v_raw = 0U;
    pm.cal.i_raw = 256U;
    TEST_ASSERT_EQUAL(PM_ERR_INVALID, pm_read(&pm));
}

static void test_calibrate_refuses(void)
{
    pm_cal_t before;

    start();
    before = pm.cal;
    TEST_ASSERT_EQUAL(PM_ERR_INVALID, pm_zero(&pm));
    TEST_ASSERT_EQUAL(PM_ERR_INVALID, pm_calibrate(&pm, 230000U, 10000U));

    load(10.0, 0.0);
    TEST_ASSERT_EQUAL(PM_ERR_INVALID, pm_calibrate(&pm, 0U, 10000U));
    TEST_ASSERT_EQUAL(PM_ERR_INVALID, pm_calibrate(&pm, 230000U, 0U));

    /* A motor, and a capacitor. */
    load(10.0, 32.0);
    TEST_ASSERT_EQUAL(PM_ERR_INVALID, pm_calibrate(&pm, 230000U, 10000U));
    load(10.0, -32.0);
    TEST_ASSERT_EQUAL(PM_ERR_INVALID, pm_calibrate(&pm, 230000U, 10000U));

    /* 7 counts of current, and then of voltage. */
    load(7.0 * AMPS_A_COUNT, 0.0);
    TEST_ASSERT_EQUAL(PM_ERR_INVALID, pm_calibrate(&pm, 230000U, 525U));
    mains.volts = 7.0 * VOLTS_A_COUNT;
    load(10.0, 0.0);
    TEST_ASSERT_UINT32_WITHIN(5U, 5000U, pm.data.frequency);
    TEST_ASSERT_EQUAL(PM_ERR_INVALID, pm_calibrate(&pm, 1260U, 10000U));

    /* Nothing of the calibration was touched. */
    TEST_ASSERT_EQUAL_MEMORY(&before, &pm.cal, sizeof(before));

    /* After samples were lost the last second is no longer the last. */
    mains.volts = 230.0;
    seconds(2U);
    advance(200000U);
    TEST_ASSERT_EQUAL(PM_ERR_LATE, pm_read_nb(&pm));
    TEST_ASSERT_EQUAL(PM_ERR_INVALID, pm_zero(&pm));
    TEST_ASSERT_EQUAL(PM_ERR_INVALID, pm_calibrate(&pm, 230000U, 10000U));

    /* Just within: 28 degrees, and 9 counts. */
    load(10.0, 28.0);
    TEST_ASSERT_EQUAL(PM_ERR_NONE, pm_calibrate(&pm, 230000U, 10000U));
    load(9.0 * AMPS_A_COUNT, 0.0);
    TEST_ASSERT_EQUAL(PM_ERR_NONE, pm_calibrate(&pm, 230000U, 675U));
}

static void test_before_init(void)
{
    (void)memset(&pm, 0, sizeof(pm));
    TEST_ASSERT_EQUAL(PM_ERR_INVALID, pm_read_nb(&pm));
    TEST_ASSERT_EQUAL(PM_ERR_INVALID, pm_read(&pm));
    TEST_ASSERT_EQUAL(PM_ERR_INVALID, pm_zero(&pm));
    TEST_ASSERT_EQUAL(PM_ERR_INVALID, pm_calibrate(&pm, 230000U, 10000U));
}

static void test_init_refuses(void)
{
    TEST_ASSERT_EQUAL(PM_ERR_INVALID, pm_init(&pm, &hadc, &htim, 0U));

    hadc.DMA_Handle = NULL;
    TEST_ASSERT_EQUAL(PM_ERR_INVALID, pm_init(&pm, &hadc, &htim, MHZ));
    hadc.DMA_Handle = &hdma;

#if defined(STUB_GPDMA)
    hdma.Mode = 0U;
    TEST_ASSERT_EQUAL(PM_ERR_INVALID, pm_init(&pm, &hadc, &htim, MHZ));
    hdma.Mode = DMA_LINKEDLIST_CIRCULAR;

    /* The widths CubeMX starts with, and one of the two forgotten. */
    node.LinkRegisters[NODE_CTR1_DEFAULT_OFFSET] =
        DMA_SRC_DATAWIDTH_BYTE | DMA_DEST_DATAWIDTH_BYTE | DMA_DINC_INCREMENTED;
    TEST_ASSERT_EQUAL(PM_ERR_INVALID, pm_init(&pm, &hadc, &htim, MHZ));
    node.LinkRegisters[NODE_CTR1_DEFAULT_OFFSET] =
        DMA_SRC_DATAWIDTH_HALFWORD | DMA_DEST_DATAWIDTH_WORD | DMA_DINC_INCREMENTED;
    TEST_ASSERT_EQUAL(PM_ERR_INVALID, pm_init(&pm, &hadc, &htim, MHZ));
    node.LinkRegisters[NODE_CTR1_DEFAULT_OFFSET] =
        DMA_SRC_DATAWIDTH_WORD | DMA_DEST_DATAWIDTH_HALFWORD | DMA_DINC_INCREMENTED;
    TEST_ASSERT_EQUAL(PM_ERR_INVALID, pm_init(&pm, &hadc, &htim, MHZ));

    /* An address that stands still, as CubeMX starts it, and the wrong direction. */
    node.LinkRegisters[NODE_CTR1_DEFAULT_OFFSET] =
        DMA_SRC_DATAWIDTH_HALFWORD | DMA_DEST_DATAWIDTH_HALFWORD;
    TEST_ASSERT_EQUAL(PM_ERR_INVALID, pm_init(&pm, &hadc, &htim, MHZ));
    node.LinkRegisters[NODE_CTR1_DEFAULT_OFFSET] =
        DMA_SRC_DATAWIDTH_HALFWORD | DMA_DEST_DATAWIDTH_HALFWORD | DMA_DINC_INCREMENTED;
    node.LinkRegisters[NODE_CTR2_DEFAULT_OFFSET] = DMA_CTR2_DREQ;
    TEST_ASSERT_EQUAL(PM_ERR_INVALID, pm_init(&pm, &hadc, &htim, MHZ));
    node.LinkRegisters[NODE_CTR2_DEFAULT_OFFSET] = DMA_CTR2_SWREQ;
    TEST_ASSERT_EQUAL(PM_ERR_INVALID, pm_init(&pm, &hadc, &htim, MHZ));
    node.LinkRegisters[NODE_CTR2_DEFAULT_OFFSET] = DMA_PERIPH_TO_MEMORY;

    /* A list with nothing in it, and none. */
    list.Head = NULL;
    TEST_ASSERT_EQUAL(PM_ERR_INVALID, pm_init(&pm, &hadc, &htim, MHZ));
    hdma.LinkedListQueue = NULL;
    TEST_ASSERT_EQUAL(PM_ERR_INVALID, pm_init(&pm, &hadc, &htim, MHZ));
#else
    hdma.Init.Mode = DMA_NORMAL;
    TEST_ASSERT_EQUAL(PM_ERR_INVALID, pm_init(&pm, &hadc, &htim, MHZ));
    hdma.Init.Mode             = DMA_CIRCULAR;
    hdma.Init.MemDataAlignment = DMA_MDATAALIGN_WORD;
    TEST_ASSERT_EQUAL(PM_ERR_INVALID, pm_init(&pm, &hadc, &htim, MHZ));
    hdma.Init.MemDataAlignment    = DMA_MDATAALIGN_HALFWORD;
    hdma.Init.PeriphDataAlignment = DMA_PDATAALIGN_WORD;
    TEST_ASSERT_EQUAL(PM_ERR_INVALID, pm_init(&pm, &hadc, &htim, MHZ));
    hdma.Init.PeriphDataAlignment = DMA_PDATAALIGN_HALFWORD;
    hdma.Init.MemInc              = DMA_MINC_DISABLE;
    TEST_ASSERT_EQUAL(PM_ERR_INVALID, pm_init(&pm, &hadc, &htim, MHZ));
    hdma.Init.MemInc    = DMA_MINC_ENABLE;
    hdma.Init.Direction = DMA_MEMORY_TO_PERIPH;
    TEST_ASSERT_EQUAL(PM_ERR_INVALID, pm_init(&pm, &hadc, &htim, MHZ));
#endif

    TEST_ASSERT_FALSE(adc_on);
    TEST_ASSERT_FALSE(tim_on);
    TEST_ASSERT_EQUAL(PM_ERR_INVALID, pm_read_nb(&pm));
    TEST_ASSERT_EQUAL(PM_ERR_INVALID, pm_read(&pm));
    TEST_ASSERT_EQUAL(PM_ERR_INVALID, pm_zero(&pm));
    TEST_ASSERT_EQUAL(PM_ERR_INVALID, pm_calibrate(&pm, 230000U, 10000U));
}

static void test_the_hal_refuses(void)
{
    adc_answer = HAL_ERROR;
    TEST_ASSERT_EQUAL(PM_ERR_HAL, pm_init(&pm, &hadc, &htim, MHZ));
    TEST_ASSERT_EQUAL(PM_ERR_INVALID, pm_read_nb(&pm));
    TEST_ASSERT_FALSE(tim_on);

    adc_answer = HAL_OK;
    tim_answer = HAL_BUSY;
    TEST_ASSERT_EQUAL(PM_ERR_HAL, pm_init(&pm, &hadc, &htim, MHZ));
    TEST_ASSERT_EQUAL(PM_ERR_INVALID, pm_read_nb(&pm));

    /* No DMA is left writing into a handle the user takes for dead. */
    TEST_ASSERT_FALSE(adc_on);

    tim_answer = HAL_OK;
    start();
    seconds(1U);
}

static void test_16_bits_to_the_ends(void)
{
    mains.counts  = 16.0;
    mains.center  = 32768.0;
    mains.adc_max = 65535.0;
    mains.angle   = 45.0;
    start_calibrated();
    check_all(1.0);

    /* Far over the range: both channels jump from 0 to 65535 and back, with no
       sample in between. */
    cycle      += 0.003;
    mains.volts = 1e6;
    load(1e6, 0.0);
    TEST_ASSERT_UINT32_WITHIN(20U * 256U, 32767U * 256U, pm.priv.raw_voltage);
    TEST_ASSERT_UINT32_WITHIN(20U * 256U, 32767U * 256U, pm.priv.raw_current);
    TEST_ASSERT_INT32_WITHIN(3, 1000, pm.data.pf);
    TEST_ASSERT_GREATER_THAN(0, pm.data.power);
}

static void test_a_calibration_that_makes_no_sense(void)
{
    start_calibrated();

    /* It must not wrap round to something that looks right. */
    pm.cal.v_mv  = 4000000000U;
    pm.cal.i_ma  = 2000000000U;
    pm.cal.i_raw = 1U;
    seconds(1U);
    TEST_ASSERT_EQUAL_INT32(INT32_MAX, pm.data.power);
    TEST_ASSERT_EQUAL_UINT32(INT32_MAX, pm.data.voltage);
    TEST_ASSERT_EQUAL_UINT32(INT32_MAX, pm.data.apparent);

    pm.cal.phase_cos = -65536;
    seconds(1U);
    TEST_ASSERT_EQUAL_INT32(-INT32_MAX, pm.data.power);
}

static void test_read_waits_for_a_second(void)
{
    uint64_t begin;

    start();
    TEST_ASSERT_EQUAL(PM_ERR_NONE, pm_read(&pm));
    TEST_ASSERT_UINT32_WITHIN(60000U, 2050000U, (uint32_t)now_us);
    TEST_ASSERT_UINT32_WITHIN(60U, 2050U, pauses);

    begin = now_us;
    TEST_ASSERT_EQUAL(PM_ERR_NONE, pm_read(&pm));
    TEST_ASSERT_UINT32_WITHIN(20000U, 1000000U, (uint32_t)(now_us - begin));

    /* Asked again after a while, it measures a second from there. */
    advance(5000000U);
    begin = now_us;
    TEST_ASSERT_EQUAL(PM_ERR_NONE, pm_read(&pm));
    TEST_ASSERT_UINT32_WITHIN(20000U, 1020000U, (uint32_t)(now_us - begin));
    TEST_ASSERT_EQUAL_UINT32(1U, pm.data.late);

    /* As well when the DMA is where it was left, by chance. */
    advance(11000000U);
    TEST_ASSERT_EQUAL(PM_ERR_NONE, pm_read(&pm));

    /* An ADC that is dead for good does not hold it. */
    adc_on     = false;
    adc_answer = HAL_ERROR;
    begin      = now_us;
    TEST_ASSERT_EQUAL(PM_ERR_NO_SAMPLES, pm_read(&pm));
    TEST_ASSERT_LESS_THAN(250000U, (uint32_t)(now_us - begin));
}

static void test_read_bare_metal(void)
{
    bare = true;
    start();
    TEST_ASSERT_EQUAL(PM_ERR_NONE, pm_read(&pm));
    TEST_ASSERT_EQUAL_UINT32(5000U, pm.data.frequency);
}

static void test_the_tick_goes_round(void)
{
    /* 2^32 ms are 49 days. */
    now_us  = (0xFFFFFFFFULL * 1000U) - 1500000U;
    next_us = now_us + 100U;
    start();
    seconds(4U);
    TEST_ASSERT_EQUAL_UINT32(0U, pm.data.late);
    TEST_ASSERT_EQUAL_UINT32(5000U, pm.data.frequency);
}

static void test_null_pointers_are_caught_by_assert(void)
{
    /* It has to live through the longjmp(). */
    volatile int call;

    assert_expected = true;

    for (call = 0; call < NULL_CALLS; call++)
    {
        if (setjmp(assert_jump) == 0)
        {
            switch (call)
            {
                case 0: (void)pm_init(NULL, &hadc, &htim, MHZ); break;
                case 1: (void)pm_init(&pm, NULL, &htim, MHZ); break;
                case 2: (void)pm_init(&pm, &hadc, NULL, MHZ); break;
                case 3: (void)pm_read(NULL); break;
                case 4: (void)pm_read_nb(NULL); break;
                case 5: (void)pm_zero(NULL); break;
                default: (void)pm_calibrate(NULL, 230000U, 10000U); break;
            }

            TEST_FAIL_MESSAGE("a NULL went through");
        }
    }

    TEST_ASSERT_EQUAL_UINT32(NULL_CALLS, asserts);
}

/*
 * ****************************************************************************************************
 * main
 * ****************************************************************************************************
*/

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_a_heater);
    RUN_TEST(test_init_sets_the_timer_to_4_khz);
    RUN_TEST(test_motors_and_capacitors);
    RUN_TEST(test_every_mains_frequency);
    RUN_TEST(test_the_sensors_angle_is_calibrated_away);
    RUN_TEST(test_a_sensor_on_backwards);
    RUN_TEST(test_power_that_flows_back);
    RUN_TEST(test_a_dimmer);
    RUN_TEST(test_a_voltage_that_is_no_sine);
    RUN_TEST(test_a_noisy_voltage_makes_no_cycles);
    RUN_TEST(test_a_small_load);
    RUN_TEST(test_nothing_switched_on);
    RUN_TEST(test_the_zero_is_out_of_every_load);
    RUN_TEST(test_energy);
    RUN_TEST(test_no_pair_is_missed_or_taken_twice);
    RUN_TEST(test_the_counter_at_the_end_of_the_ring);
    RUN_TEST(test_half_a_pair_is_left);
    RUN_TEST(test_every_100_ms_is_enough);
    RUN_TEST(test_a_late_loop);
    RUN_TEST(test_late_in_the_first_second);
    RUN_TEST(test_the_adc_stops);
    RUN_TEST(test_the_timer_is_stopped_for_a_while);
    RUN_TEST(test_no_mains);
    RUN_TEST(test_the_center_moves);
    RUN_TEST(test_no_mains_at_the_start);
    RUN_TEST(test_other_frequencies_are_no_mains);
    RUN_TEST(test_before_calibration_in_counts);
    RUN_TEST(test_results_are_rounded);
    RUN_TEST(test_a_restored_calibration);
    RUN_TEST(test_a_blank_calibration);
    RUN_TEST(test_calibrate_refuses);
    RUN_TEST(test_before_init);
    RUN_TEST(test_init_refuses);
    RUN_TEST(test_the_hal_refuses);
    RUN_TEST(test_16_bits_to_the_ends);
    RUN_TEST(test_a_calibration_that_makes_no_sense);
    RUN_TEST(test_read_waits_for_a_second);
    RUN_TEST(test_read_bare_metal);
    RUN_TEST(test_the_tick_goes_round);
    RUN_TEST(test_null_pointers_are_caught_by_assert);
    return UNITY_END();
}
