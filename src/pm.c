/**
 * @file        pm.c
 * @brief       Mains power meter on the ADC: voltage, current, power, frequency and energy.
 *
 * @author      Nima Askari (NimaLTD)
 * @website     https://nimaltd.com
 * @email       nima.askari@gmail.com
 * @github      https://www.github.com/nimaltd
 * @linkedin    https://www.linkedin.com/in/nimaltd
 * @youtube     https://www.youtube.com/@nimaltd
 * @instagram   https://instagram.com/github.nimaltd
 *
 * @copyright   (c) 2026 Nima Askari (NimaLTD)
 *              SPDX-License-Identifier: Apache-2.0
 *              See LICENSE.md in the project root for the full license text.
 */

/*
 * ****************************************************************************************************
 * Includes
 * ****************************************************************************************************
*/

#include "pm.h"
#include <string.h>
#include "osal.h"

/*
 * ****************************************************************************************************
 * Macros
 * ****************************************************************************************************
*/

/* Pairs of samples a second. The timer counts us, so a pair every 250. */
#define PM_RATE                 4000U
#define PM_PERIOD_US            (1000000U / PM_RATE)

/* A second is measured in whole cycles, so it ends with the first one that starts
   after PM_RATE pairs. At 40 Hz that takes 100 more. With none, there is no mains. */
#define PM_COUNT_MAX            (PM_RATE + 100U)

/* Hundredths of a Hz. Anything else that goes up and down is not the mains. */
#define PM_FREQUENCY_MIN        4000U
#define PM_FREQUENCY_MAX        7000U

/* A quarter of a cycle at 50 Hz, in pairs. */
#define PM_LAG                  20U

/* The ring holds 110 ms, less the PM_LAG pairs before the first unread one. */
#define PM_LATE_MS              100U

/* A cycle starts somewhere between two samples: in 1/256 of the way. */
#define PM_PARTS                256

/* An rms is in 1/256 of an ADC count, and a square of two in 1/65536. */
#define PM_RMS_ONE              256
#define PM_ONE                  65536

/* 1 Wh in mW times samples. */
#define PM_WH                   (3600LL * 1000LL * (int64_t)PM_RATE)

/* The smallest rms to calibrate with, 8 counts. Below it the noise is too much of it. */
#define PM_CAL_MIN              (8U * 256U)

/* A GPDMA (H5, U5...) counts the bytes left, the others the half words. */
#if defined(DMA_CBR1_BNDT)
#define PM_DMA_PAIR             4U
#else
#define PM_DMA_PAIR             2U
#endif

/*
 * ****************************************************************************************************
 * Private function prototypes
 * ****************************************************************************************************
*/

static bool     pm_dma_ok(const DMA_HandleTypeDef *hdma);
static bool     pm_start(pm_t *handle);
static bool     pm_sample(pm_t *handle);
static void     pm_restart(pm_t *handle, bool synced, int32_t part);
static uint32_t pm_frequency(const pm_t *handle, int32_t part);
static void     pm_finish(pm_t *handle, uint32_t frequency);
static void     pm_results(pm_t *handle);
static int64_t  pm_product(const pm_sums_t *sums, uint64_t xy, uint32_t x, uint32_t y);
static int64_t  pm_reactive(int64_t active, int64_t lagged, uint32_t frequency);
static uint32_t pm_current(const pm_t *handle);
static int32_t  pm_power(uint32_t voltage, int64_t current);
static void     pm_count(int32_t *total, int64_t *part, int64_t power, uint32_t samples);
static uint32_t pm_sqrt(uint64_t value);
static int64_t  pm_divide(int64_t value, int64_t by);
static int32_t  pm_fit(int64_t value);

/*
 * ****************************************************************************************************
 * Public function implementations
 * ****************************************************************************************************
*/

/*****************************************************************************************************/
/**
 * @brief Set up a meter and start measuring, on an ADC with its DMA and a timer.
 *
 * @param[out] handle  Handle to set up. The DMA writes into it from here on.
 * @param[in]  hadc    The ADC, from CubeMX: voltage and current, started by the timer's TRGO.
 * @param[in]  htim    The timer, from CubeMX. pm sets its period.
 * @param[in]  mhz     The timer's clock in MHz: APB1 or APB2 Timer clocks in CubeMX, by its bus.
 * @return PM_ERR_NONE, or the PM_ERR_ value that says what went wrong.
 */
pm_err_t pm_init(pm_t *handle, ADC_HandleTypeDef *hadc, TIM_HandleTypeDef *htim, uint16_t mhz)
{
    pm_err_t err = PM_ERR_INVALID;

    assert_param(handle != NULL);
    assert_param(hadc != NULL);
    assert_param(htim != NULL);

    /* No ADC marks the handle as not set up, and every call refuses it. */
    (void)memset(handle, 0, sizeof(*handle));

    /* Runs once. A check that fails breaks out to the one return at the end. */
    do
    {
        if ((mhz == 0U) || !pm_dma_ok(hadc->DMA_Handle))
        {
            break;
        }

        /* Not calibrated, voltage and current are ADC counts. */
        handle->cal.v_raw     = PM_RMS_ONE;
        handle->cal.v_mv      = 1U;
        handle->cal.i_raw     = PM_RMS_ONE;
        handle->cal.i_ma      = 1U;
        handle->cal.phase_cos = PM_ONE;

        /* Each period of the timer starts the ADC. The update makes it take the
           prescaler at once, before the ADC listens. */
        __HAL_TIM_SET_PRESCALER(htim, (uint32_t)mhz - 1U);
        __HAL_TIM_SET_AUTORELOAD(htim, PM_PERIOD_US - 1U);
        MODIFY_REG(htim->Instance->CR2, TIM_CR2_MMS, TIM_TRGO_UPDATE);
        htim->Instance->EGR = TIM_EGR_UG;

        handle->priv.hadc = hadc;
        if (!pm_start(handle) || (HAL_TIM_Base_Start(htim) != HAL_OK))
        {
            /* The DMA must not write into a handle that is not in use. */
            (void)HAL_ADC_Stop_DMA(hadc);
            handle->priv.hadc = NULL;
            err               = PM_ERR_HAL;
            break;
        }

        handle->priv.tick   = HAL_GetTick();
        handle->data.result = PM_ERR_BUSY;
        err                 = PM_ERR_NONE;
    }
    while (false);

    return err;
}

/*****************************************************************************************************/
/**
 * @brief Wait for the next second to be measured. Not from an interrupt.
 *
 * @param[in,out] handle  Handle from pm_init().
 * @return PM_ERR_NONE, or the PM_ERR_ value that says what went wrong.
 */
pm_err_t pm_read(pm_t *handle)
{
    pm_err_t err = pm_read_nb(handle);

    /* Nobody asked since the last pm_read(), so having missed samples until now is
       no error: the second starts here. handle->data.late has counted it. */
    if ((err == PM_ERR_LATE) || (err == PM_ERR_NO_SAMPLES))
    {
        err = PM_ERR_BUSY;
    }

    /* With an RTOS the other threads run meanwhile. */
    while (err == PM_ERR_BUSY)
    {
        osal_pause();
        err = pm_read_nb(handle);
    }

    return err;
}

/*****************************************************************************************************/
/**
 * @brief The same without waiting. Call it on every pass of the loop, at least every 100 ms.
 *
 * @param[in,out] handle  Handle from pm_init().
 * @return PM_ERR_BUSY until a second is over, then PM_ERR_NONE with new results, or the PM_ERR_
 *         value that says what went wrong.
 */
pm_err_t pm_read_nb(pm_t *handle)
{
    pm_err_t err = PM_ERR_INVALID;
    uint32_t now;
    uint32_t left;
    uint16_t end;

    assert_param(handle != NULL);

    /* Runs once. A check that fails breaks out to the one return at the end. */
    do
    {
        /* A calibration of zeros comes from an EEPROM nobody has written yet. */
        if ((handle->priv.hadc == NULL) || (handle->cal.v_raw == 0U) || (handle->cal.i_raw == 0U))
        {
            break;
        }

        /* The pair the DMA writes now. Its counter runs down, and only whole
           pairs count: the voltage may be there and the current not yet. */
        now  = HAL_GetTick();
        left = __HAL_DMA_GET_COUNTER(handle->priv.hadc->DMA_Handle);
        end  = (uint16_t)((((PM_RING * PM_DMA_PAIR) - left) / PM_DMA_PAIR) % PM_RING);

        if ((now - handle->priv.tick) > PM_LATE_MS)
        {
            if (end == handle->priv.next)
            {
                /* Nothing came all this time. An ADC that could not hand on a
                   value stops for good, so it is started again. */
                err = PM_ERR_NO_SAMPLES;
                (void)HAL_ADC_Stop_DMA(handle->priv.hadc);
                (void)pm_start(handle);
            }
            else
            {
                /* The DMA went round and over samples that were not taken. */
                err               = PM_ERR_LATE;
                handle->priv.next = end;
                handle->data.late++;
            }

            pm_restart(handle, false, 0);
            handle->priv.tick   = now;
            handle->data.result = err;
            break;
        }

        err = PM_ERR_BUSY;
        if (handle->priv.next != end)
        {
            handle->priv.tick = now;
        }

        while (handle->priv.next != end)
        {
            if (pm_sample(handle))
            {
                err                 = PM_ERR_NONE;
                handle->data.result = err;
            }
        }
    }
    while (false);

    return err;
}

/*****************************************************************************************************/
/**
 * @brief Take the last second as one with no load.
 *
 * @param[in,out] handle  Handle from pm_init(), after a pm_read() with nothing switched on.
 * @return PM_ERR_NONE, or PM_ERR_INVALID when the last read did not work, or had no mains.
 */
pm_err_t pm_zero(pm_t *handle)
{
    pm_err_t err = PM_ERR_INVALID;

    assert_param(handle != NULL);

    /* Without the mains on, nothing leaks into the current yet. With no init there
       is no frequency either. */
    if ((handle->data.result == PM_ERR_NONE) && (handle->data.frequency != 0U))
    {
        handle->cal.noise         = handle->priv.raw_current;
        handle->cal.zero_active   = handle->priv.raw_active;
        handle->cal.zero_reactive = handle->priv.raw_reactive;
        err                       = PM_ERR_NONE;
    }

    return err;
}

/*****************************************************************************************************/
/**
 * @brief Take the last second as one with this voltage and current, through a resistive load.
 *
 * @param[in,out] handle      Handle from pm_init(), after a pm_read() with the load on.
 * @param[in]     voltage_mv  The voltage in mV, from another meter.
 * @param[in]     current_ma  The current in mA, from another meter.
 * @return PM_ERR_NONE, or PM_ERR_INVALID: an argument of 0, no mains in the last second, too
 *         little voltage or current, or a load that is not a resistor.
 */
pm_err_t pm_calibrate(pm_t *handle, uint32_t voltage_mv, uint32_t current_ma)
{
    pm_err_t err = PM_ERR_INVALID;
    int64_t  active;
    int64_t  reactive;
    uint32_t current;
    uint32_t length;

    assert_param(handle != NULL);

    /* Runs once. A check that fails breaks out to the one return at the end. */
    do
    {
        if ((handle->data.result != PM_ERR_NONE) || (handle->data.frequency == 0U) ||
            (voltage_mv == 0U) || (current_ma == 0U))
        {
            break;
        }

        current = pm_current(handle);
        if ((handle->priv.raw_voltage < PM_CAL_MIN) || (current < PM_CAL_MIN))
        {
            break;
        }

        /* A resistor's current is in step with the voltage, so any angle between
           them comes from the sensors. Over 30 degrees, it is no resistor. */
        active   = (int64_t)handle->priv.raw_active - handle->cal.zero_active;
        reactive = (int64_t)handle->priv.raw_reactive - handle->cal.zero_reactive;
        length   = pm_sqrt((uint64_t)((active * active) + (reactive * reactive)));
        if ((2 * ((reactive < 0) ? -reactive : reactive)) > (int64_t)length)
        {
            break;
        }

        /* Backwards on its wire, a current sensor is half a cycle off, and the
           cosine is below 0. That is put right with the rest. */
        handle->cal.phase_cos = (int32_t)pm_divide(active * PM_ONE, length);
        handle->cal.phase_sin = (int32_t)pm_divide(reactive * PM_ONE, length);

        handle->cal.v_raw = handle->priv.raw_voltage;
        handle->cal.v_mv  = voltage_mv;
        handle->cal.i_raw = current;
        handle->cal.i_ma  = current_ma;
        err               = PM_ERR_NONE;
    }
    while (false);

    return err;
}

/*
 * ****************************************************************************************************
 * Private function implementations
 * ****************************************************************************************************
*/

/*****************************************************************************************************/
/**
 * @brief Say whether the ADC's DMA goes round, and moves half words.
 *
 * @param[in] hdma  The DMA CubeMX linked to the ADC, or NULL.
 * @return true when it does.
 */
static bool pm_dma_ok(const DMA_HandleTypeDef *hdma)
{
    bool ok = false;

    if (hdma != NULL)
    {
#if defined(DMA_CBR1_BNDT)
        /* A GPDMA goes round as a linked list, and its setup is in the list. CubeMX starts
           with bytes, which would keep half of each value, and an address that stands still. */
        ok = (hdma->Mode == DMA_LINKEDLIST_CIRCULAR) && (hdma->LinkedListQueue != NULL) &&
             (hdma->LinkedListQueue->Head != NULL) &&
             ((hdma->LinkedListQueue->Head->LinkRegisters[NODE_CTR1_DEFAULT_OFFSET] &
               (DMA_CTR1_SDW_LOG2 | DMA_CTR1_DDW_LOG2 | DMA_CTR1_DINC)) ==
              (DMA_SRC_DATAWIDTH_HALFWORD | DMA_DEST_DATAWIDTH_HALFWORD | DMA_DINC_INCREMENTED)) &&
             ((hdma->LinkedListQueue->Head->LinkRegisters[NODE_CTR2_DEFAULT_OFFSET] &
               (DMA_CTR2_DREQ | DMA_CTR2_SWREQ)) == DMA_PERIPH_TO_MEMORY);
#else
        /* Both widths: with its FIFO off, the DMA of an F2, F4, F7 or H7 writes as wide as
           it reads, and a word would go past the end of the ring. */
        ok = (hdma->Init.Mode == DMA_CIRCULAR) && (hdma->Init.Direction == DMA_PERIPH_TO_MEMORY) &&
             (hdma->Init.MemInc == DMA_MINC_ENABLE) &&
             (hdma->Init.PeriphDataAlignment == DMA_PDATAALIGN_HALFWORD) &&
             (hdma->Init.MemDataAlignment == DMA_MDATAALIGN_HALFWORD);
#endif
    }

    return ok;
}

/*****************************************************************************************************/
/**
 * @brief Start the ADC, with its DMA at the start of the ring.
 *
 * @param[in,out] handle  Handle with its ADC.
 * @return true when the HAL did.
 */
static bool pm_start(pm_t *handle)
{
    handle->priv.next = 0U;

    return HAL_ADC_Start_DMA(handle->priv.hadc, (uint32_t *)handle->priv.ring, 2U * PM_RING) == HAL_OK;
}

/*****************************************************************************************************/
/**
 * @brief Take the next pair out of the ring.
 *
 * @param[in,out] handle  Handle with a pair to take.
 * @return true when a second was over before it, and the results are new.
 */
static bool pm_sample(pm_t *handle)
{
    bool       ready = false;
    pm_sums_t  *sums = &handle->priv.sums;
    uint32_t   back  = (handle->priv.next >= PM_LAG) ? (handle->priv.next - PM_LAG)
                                                     : (handle->priv.next + PM_RING - PM_LAG);
    uint32_t   last  = (handle->priv.next != 0U) ? (handle->priv.next - 1U) : (PM_RING - 1U);
    uint32_t   v     = handle->priv.ring[2U * handle->priv.next];
    uint32_t   i     = handle->priv.ring[(2U * handle->priv.next) + 1U];
    uint32_t   q     = handle->priv.ring[2U * back];
    int32_t    above = (int32_t)v - handle->priv.center;
    int32_t    part;

    /* A cycle starts where the voltage comes up through its center. It has to have
       been well below, or noise around the center would make cycles of its own. */
    if (above < -handle->priv.level)
    {
        handle->priv.low = true;
    }
    else if (handle->priv.low && (above >= 0))
    {
        /* How long before this sample it did, on a line from the last one, which
           was below the center. Without it 50 Hz would jump by 0.01. */
        handle->priv.low = false;
        part             = (PM_PARTS * above) / ((int32_t)v - (int32_t)handle->priv.ring[2U * last]);
        sums->cycles++;

        if (!handle->priv.synced)
        {
            pm_restart(handle, true, part);
        }
        else if (sums->count >= PM_RATE)
        {
            pm_finish(handle, pm_frequency(handle, part));
            pm_restart(handle, true, part);
            ready = true;
        }
        else
        {
            /* A cycle in the middle of the second. */
        }
    }
    else
    {
        /* On its way down, or up again but not through the center yet. */
    }

    if (sums->count >= PM_COUNT_MAX)
    {
        /* No cycle for all this time: no mains. The first second always ends here,
           as it is there to find the center, and is no result. */
        ready = (handle->priv.level != 0);
        pm_finish(handle, 0U);
        pm_restart(handle, false, 0);
    }

    /* The samples as they are. Their center is taken off the sums at the end, and
       exactly, so nothing has to be known before. */
    sums->vv += v * v;
    sums->ii += i * i;
    sums->vi += v * i;
    sums->qi += q * i;
    sums->v  += v;
    sums->i  += i;
    sums->q  += q;
    sums->count++;

    /* No %, which a Cortex-M0 has no instruction for, 4000 times a second. */
    handle->priv.next++;
    if (handle->priv.next == PM_RING)
    {
        handle->priv.next = 0U;
    }

    return ready;
}

/*****************************************************************************************************/
/**
 * @brief Start a second.
 *
 * @param[in,out] handle  Handle to clear the sums of.
 * @param[in]     synced  true when it starts with a cycle.
 * @param[in]     part    How long before its first sample the cycle started, in 1/256 of one.
 */
static void pm_restart(pm_t *handle, bool synced, int32_t part)
{
    (void)memset(&handle->priv.sums, 0, sizeof(handle->priv.sums));
    handle->priv.low        = false;
    handle->priv.synced     = synced;
    handle->priv.start_part = part;
}

/*****************************************************************************************************/
/**
 * @brief The mains frequency, from the cycles of the second.
 *
 * @param[in] handle  Handle with its sums.
 * @param[in] part    How long before the next sample its last cycle ended, in 1/256 of one.
 * @return Hundredths of a Hz, or 0 when that is no mains frequency.
 */
static uint32_t pm_frequency(const pm_t *handle, int32_t part)
{
    uint32_t length    = (handle->priv.sums.count * (uint32_t)PM_PARTS) +
                         (uint32_t)(handle->priv.start_part - part);
    uint32_t frequency = (uint32_t)((((uint64_t)handle->priv.sums.cycles * PM_RATE * 100U * PM_PARTS) +
                                     (length / 2U)) / length);

    if ((frequency < PM_FREQUENCY_MIN) || (frequency > PM_FREQUENCY_MAX))
    {
        frequency = 0U;
    }

    return frequency;
}

/*****************************************************************************************************/
/**
 * @brief End a second: turn its sums into rms and parts of the current, then into results.
 *
 * @param[in,out] handle     Handle with its sums.
 * @param[in]     frequency  Of the mains, in hundredths of a Hz, or 0.
 */
static void pm_finish(pm_t *handle, uint32_t frequency)
{
    const pm_sums_t *sums    = &handle->priv.sums;
    int64_t         vv       = pm_product(sums, sums->vv, sums->v, sums->v);
    int64_t         ii       = pm_product(sums, sums->ii, sums->i, sums->i);
    int64_t         active   = pm_product(sums, sums->vi, sums->v, sums->i);
    int64_t         reactive = 0;
    bool            first    = (handle->priv.level == 0);

    if (frequency != 0U)
    {
        reactive = pm_reactive(active, pm_product(sums, sums->qi, sums->q, sums->i), frequency);
    }

    handle->priv.raw_voltage  = pm_sqrt((uint64_t)vv);
    handle->priv.raw_current  = pm_sqrt((uint64_t)ii);
    handle->priv.raw_active   = 0;
    handle->priv.raw_reactive = 0;

    /* Over the voltage, a power is the part of the current that makes it. Kept that
       way a small load is measured far below the noise of the current's rms. */
    if (handle->priv.raw_voltage != 0U)
    {
        handle->priv.raw_active   = pm_fit(pm_divide(active * PM_RMS_ONE, handle->priv.raw_voltage));
        handle->priv.raw_reactive = pm_fit(pm_divide(reactive * PM_RMS_ONE, handle->priv.raw_voltage));
    }

    /* For the next second's cycles. Never 0, which says there was no second yet. */
    handle->priv.center = (int32_t)(sums->v / sums->count);
    handle->priv.level  = (int32_t)(handle->priv.raw_voltage / (2U * PM_RMS_ONE)) + 1;

    if (!first)
    {
        handle->data.frequency = frequency;
        pm_results(handle);
    }
}

/*****************************************************************************************************/
/**
 * @brief Turn what the second measured into mV, mA, mW and Wh by the calibration.
 *
 * @param[in,out] handle  Handle with new raw values.
 */
static void pm_results(pm_t *handle)
{
    const pm_cal_t *cal     = &handle->cal;
    int64_t        active   = (int64_t)handle->priv.raw_active - cal->zero_active;
    int64_t        reactive = (int64_t)handle->priv.raw_reactive - cal->zero_reactive;
    int64_t        turned;
    int64_t        voltage;
    int64_t        current;
    int32_t        power;

    /* Turn the current back by the angle between the sensors. */
    turned   = pm_divide((active * cal->phase_cos) + (reactive * cal->phase_sin), PM_ONE);
    reactive = pm_divide((reactive * cal->phase_cos) - (active * cal->phase_sin), PM_ONE);

    /* All three currents in 1/256 of a mA from here, up to 8 kA. */
    active   = pm_fit(pm_divide(turned * cal->i_ma, cal->i_raw));
    reactive = pm_fit(pm_divide(reactive * cal->i_ma, cal->i_raw));
    current  = pm_fit(pm_divide((int64_t)pm_current(handle) * PM_RMS_ONE * cal->i_ma, cal->i_raw));

    voltage  = pm_divide((int64_t)handle->priv.raw_voltage * cal->v_mv, cal->v_raw);

    handle->data.voltage  = (uint32_t)pm_fit(voltage);
    handle->data.current  = (uint32_t)pm_fit(pm_divide(current, PM_RMS_ONE));
    handle->data.power    = pm_power(handle->data.voltage, active);
    handle->data.reactive = pm_power(handle->data.voltage, reactive);
    handle->data.apparent = (uint32_t)pm_power(handle->data.voltage, current);

    /* Never less than the power, which is the finer of the two for a small load. */
    power = (handle->data.power < 0) ? -handle->data.power : handle->data.power;
    if (handle->data.apparent < (uint32_t)power)
    {
        handle->data.apparent = (uint32_t)power;
    }

    handle->data.pf = 0;
    if (handle->data.apparent != 0U)
    {
        handle->data.pf = (int32_t)pm_divide((int64_t)handle->data.power * 1000,
                                             handle->data.apparent);
    }

    pm_count(&handle->data.wh, &handle->priv.wh_part, handle->data.power, handle->priv.sums.count);
    pm_count(&handle->data.vah, &handle->priv.vah_part, handle->data.apparent,
             handle->priv.sums.count);
    pm_count(&handle->data.varh, &handle->priv.varh_part, handle->data.reactive,
             handle->priv.sums.count);
}

/*****************************************************************************************************/
/**
 * @brief The mean product of two signals, each less its own mean.
 *
 * @param[in] sums  For the number of samples.
 * @param[in] xy    The sum of their products.
 * @param[in] x     The sum of the first.
 * @param[in] y     The sum of the second.
 * @return The mean in 1/65536 of a count squared.
 */
static int64_t pm_product(const pm_sums_t *sums, uint64_t xy, uint32_t x, uint32_t y)
{
    /* 16 bit samples, 4100 of them, fit in 56 bits here. */
    int64_t product = (int64_t)(xy * sums->count) - (int64_t)((uint64_t)x * y);

    return ((product / (int64_t)sums->count) * PM_ONE) / (int64_t)sums->count;
}

/*****************************************************************************************************/
/**
 * @brief The reactive power, from the power and the one with the voltage of 5 ms before.
 *
 * @param[in] active     The power.
 * @param[in] lagged     The power with the voltage PM_LAG samples late.
 * @param[in] frequency  Of the mains, in hundredths of a Hz.
 * @return The reactive power, above 0 when the current is behind the voltage.
 */
static int64_t pm_reactive(int64_t active, int64_t lagged, uint32_t frequency)
{
    /* 5 ms are a quarter of a cycle at 50 Hz, and then lagged is the answer. At
       another frequency they are this angle more, in 1/65536 of a radian:
       pi / 2 x (f - 50) / 50. */
    int64_t angle  = (((int64_t)frequency - 5000) * 102944) / 5000;
    int64_t square = (angle * angle) / PM_ONE;
    int64_t fourth = (square * square) / PM_ONE;

    /* The first terms of the two series, good to 1 in 10000 up to 70 Hz. */
    int64_t cosine = PM_ONE - (square / 2) + (fourth / 24);
    int64_t sine   = (angle * (PM_ONE - (square / 6) + (fourth / 120))) / PM_ONE;

    return ((lagged * PM_ONE) + (active * sine)) / cosine;
}

/*****************************************************************************************************/
/**
 * @brief The rms current of the last second, less what pm_zero() found.
 *
 * @param[in] handle  Handle with new raw values.
 * @return The rms in 1/256 of a count.
 */
static uint32_t pm_current(const pm_t *handle)
{
    const pm_cal_t *cal     = &handle->cal;
    int64_t        active   = (int64_t)handle->priv.raw_active - cal->zero_active;
    int64_t        reactive = (int64_t)handle->priv.raw_reactive - cal->zero_reactive;
    int64_t        leak     = ((active * cal->zero_active) + (reactive * cal->zero_reactive)) / PM_ONE;
    int64_t        square   = (int64_t)((uint64_t)handle->priv.raw_current * handle->priv.raw_current);
    uint32_t       current  = 0U;

    /* Noise adds to the squares, not to the current. What leaks in from the voltage
       is in there as well, and in step with a load, so it counts twice more with it:
       (load + leak)^2 is load^2 + leak^2 + 2 x load x leak. */
    square -= (int64_t)((uint64_t)cal->noise * cal->noise) + (2 * leak);
    if (square > 0)
    {
        current = pm_sqrt((uint64_t)square);
    }

    return current;
}

/*****************************************************************************************************/
/**
 * @brief Voltage times current.
 *
 * @param[in] voltage  mV.
 * @param[in] current  1/256 of a mA.
 * @return mW.
 */
static int32_t pm_power(uint32_t voltage, int64_t current)
{
    return pm_fit(pm_divide((int64_t)voltage * current, 1000LL * PM_RMS_ONE));
}

/*****************************************************************************************************/
/**
 * @brief Add a second to an energy.
 *
 * @param[in,out] total    The energy in whole Wh.
 * @param[in,out] part     The rest, in mW times samples. No load is too small to add up.
 * @param[in]     power    mW over the second.
 * @param[in]     samples  How long the second was.
 */
static void pm_count(int32_t *total, int64_t *part, int64_t power, uint32_t samples)
{
    *part  += power * (int64_t)samples;
    *total += (int32_t)(*part / PM_WH);
    *part  %= PM_WH;
}

/*****************************************************************************************************/
/**
 * @brief The square root, a bit at a time.
 *
 * @param[in] value  Any.
 * @return The root, rounded down.
 */
static uint32_t pm_sqrt(uint64_t value)
{
    uint64_t root = 0U;
    uint64_t bit  = 1ULL << 62U;

    while (bit != 0U)
    {
        if (value >= (root + bit))
        {
            value -= root + bit;
            root   = (root >> 1U) + bit;
        }
        else
        {
            root >>= 1U;
        }

        bit >>= 2U;
    }

    return (uint32_t)root;
}

/*****************************************************************************************************/
/**
 * @brief Divide, rounded to the nearest, half away from 0.
 *
 * @param[in] value  Any.
 * @param[in] by     Above 0.
 * @return value / by.
 */
static int64_t pm_divide(int64_t value, int64_t by)
{
    return ((value < 0) ? (value - (by / 2)) : (value + (by / 2))) / by;
}

/*****************************************************************************************************/
/**
 * @brief Hold a value within 32 bits, for a calibration that makes no sense.
 *
 * @param[in] value  Any.
 * @return value, or the nearest an int32_t holds, less one at the low end so -value fits as well.
 */
static int32_t pm_fit(int64_t value)
{
    int64_t fit = (value > INT32_MAX) ? INT32_MAX : value;

    return (int32_t)((fit < -INT32_MAX) ? -INT32_MAX : fit);
}
