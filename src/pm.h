/**
 * @file        pm.h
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

#ifndef PM_H
#define PM_H

/*
 * ****************************************************************************************************
 * Includes
 * ****************************************************************************************************
*/

#include <stdbool.h>
#include <stdint.h>

#include "main.h"
#include "pm_version.h"

#ifdef __cplusplus
extern "C"
{
#endif

/*
 * ****************************************************************************************************
 * Macros
 * ****************************************************************************************************
*/

/* Pairs of samples the DMA goes round in: 110 ms at the 4000 pairs a second pm
   takes. The loop may be 100 ms late, and a quarter of a cycle is looked back. */
#define PM_RING     440U

/*
 * ****************************************************************************************************
 * Types
 * ****************************************************************************************************
*/

/*****************************************************************************************************/
/**
 * @brief Error values returned by every function.
 */
typedef enum
{
    PM_ERR_NONE       = 0, /**< Done.                                                       */
    PM_ERR_INVALID    = 1, /**< No init, a wrong argument, or nothing to calibrate with.    */
    PM_ERR_BUSY       = 2, /**< The second is not over: call pm_read_nb() again.            */
    PM_ERR_HAL        = 3, /**< The HAL refused to start the ADC or the timer.              */
    PM_ERR_LATE       = 4, /**< pm_read_nb() came over 100 ms late, and samples are lost.   */
    PM_ERR_NO_SAMPLES = 5, /**< The ADC gives nothing: its trigger, its DMA, or the timer.  */

} pm_err_t;

/*****************************************************************************************************/
/**
 * @brief The calibration. Save it as it is, and put it back after pm_init().
 */
typedef struct
{
    uint32_t v_raw;         /**< An rms voltage in 1/256 of an ADC count,                   */
    uint32_t v_mv;          /**< and what it is in mV.                                      */
    uint32_t i_raw;         /**< An rms current in 1/256 of an ADC count,                   */
    uint32_t i_ma;          /**< and what it is in mA.                                      */
    int32_t  phase_cos;     /**< The angle between the two sensors, its cosine x 65536,     */
    int32_t  phase_sin;     /**< and its sine. A current sensor put on backwards is in it.  */
    uint32_t noise;         /**< The rms current with no load, in 1/256 of a count.         */
    int32_t  zero_active;   /**< What the voltage leaks into the current with no load,      */
    int32_t  zero_reactive; /**< in phase and a quarter of a cycle off, in 1/65536 count.   */

} pm_cal_t;

/*****************************************************************************************************/
/**
 * @brief The sums over the second under way.
 */
typedef struct
{
    uint64_t vv;     /**< Voltage squared.                                     */
    uint64_t ii;     /**< Current squared.                                     */
    uint64_t vi;     /**< Voltage times current.                               */
    uint64_t qi;     /**< Voltage a quarter of a cycle before, times current.  */
    uint32_t v;      /**< Voltage.                                             */
    uint32_t i;      /**< Current.                                             */
    uint32_t q;      /**< Voltage a quarter of a cycle before.                 */
    uint32_t count;  /**< Pairs in the sums.                                   */
    uint32_t cycles; /**< Mains cycles in them.                                */

} pm_sums_t;

/*****************************************************************************************************/
/**
 * @brief What the last second measured, and the energy so far.
 */
typedef struct
{
    uint32_t voltage;   /**< mV rms.                                     */
    uint32_t current;   /**< mA rms.                                     */
    int32_t  power;     /**< mW, below 0 when it flows back.             */
    uint32_t apparent;  /**< mVA.                                        */
    int32_t  reactive;  /**< mVAR, above 0 for a motor, below 0 for a
                             capacitor.                                  */
    int32_t  pf;        /**< Power factor in thousandths, sign of power. */
    uint32_t frequency; /**< Hundredths of a Hz, 0 with no mains.        */
    int32_t  wh;        /**< Energy in Wh. Yours to set, or to clear.    */
    int32_t  vah;       /**< Apparent energy in VAh.                     */
    int32_t  varh;      /**< Reactive energy in VARh.                    */
    uint32_t late;      /**< How often samples were lost to a late loop. */
    pm_err_t result;    /**< How the last second ended, BUSY before.     */

} pm_data_t;

/*****************************************************************************************************/
/**
 * @brief What the library keeps for itself. Not yours to read or to change.
 */
typedef struct
{
    __IO uint16_t     ring[2U * PM_RING]; /**< Voltage, current, voltage... from the DMA.   */
    ADC_HandleTypeDef *hadc;              /**< The ADC, NULL until init.                    */
    pm_sums_t         sums;               /**< The second under way.                        */
    int64_t           wh_part;            /**< What wh, vah and varh have not counted yet,  */
    int64_t           vah_part;           /**< in mW, mVA and mVAR times samples.           */
    int64_t           varh_part;          /**< Each less than one whole unit.               */
    uint32_t          tick;               /**< When samples were last taken, in ms.         */
    int32_t           center;             /**< The ADC count for 0 V, from the last second. */
    int32_t           level;              /**< How far below it a cycle has to go, 0 before
                                               the first second.                            */
    int32_t           start_part;         /**< The part of a sample the second started
                                               before its first one, in 1/256.              */
    uint16_t          next;               /**< The next pair of the ring to take.           */
    bool              low;                /**< The voltage has been below center - level.   */
    bool              synced;             /**< The second started with a cycle.             */
    uint32_t          raw_voltage;        /**< The last second, as measured: rms in 1/256   */
    uint32_t          raw_current;        /**< of a count, and the two parts of the current */
    int32_t           raw_active;         /**< in 1/65536 of one. pm_zero() and             */
    int32_t           raw_reactive;       /**< pm_calibrate() use them.                     */

} pm_priv_t;

/*****************************************************************************************************/
/**
 * @brief One meter. Declare one and hand it to pm_init(). It must not move or go away.
 */
typedef struct
{
    pm_data_t data; /**< What was measured, for you to read. */
    pm_cal_t  cal;  /**< The calibration.                    */
    pm_priv_t priv; /**< The library's own.                  */

} pm_t;

/*
 * ****************************************************************************************************
 * Public function prototypes
 * ****************************************************************************************************
*/

/*****************************************************************************************************/
/**
 * @brief Set up a meter and start measuring, on an ADC with its DMA and a timer.
 */
pm_err_t pm_init(pm_t *handle, ADC_HandleTypeDef *hadc, TIM_HandleTypeDef *htim, uint16_t mhz);

/*****************************************************************************************************/
/**
 * @brief Wait for the next second to be measured. Not from an interrupt.
 */
pm_err_t pm_read(pm_t *handle);

/*****************************************************************************************************/
/**
 * @brief The same without waiting. Call it on every pass of the loop, at least every 100 ms.
 */
pm_err_t pm_read_nb(pm_t *handle);

/*****************************************************************************************************/
/**
 * @brief Take the last second as one with no load.
 */
pm_err_t pm_zero(pm_t *handle);

/*****************************************************************************************************/
/**
 * @brief Take the last second as one with this voltage and current, through a resistive load.
 */
pm_err_t pm_calibrate(pm_t *handle, uint32_t voltage_mv, uint32_t current_ma);

#ifdef __cplusplus
}
#endif

#endif /* PM_H */
