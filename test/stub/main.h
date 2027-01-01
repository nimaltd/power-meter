/**
 * @file        main.h
 * @brief       Host stub standing in for CubeMX's main.h and the HAL's ADC, timer and DMA.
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
 * @note        This file exists only so the library can be tested on a PC. It is
 *              not part of the shipped library: a real build uses your project's
 *              own main.h. It holds what pm uses of the HAL, with the HAL's own
 *              names and values. With STUB_GPDMA defined the DMA is a GPDMA, as
 *              the H5, U5 and H7RS have it: a linked list, and a counter of bytes.
 */

#ifndef MAIN_H
#define MAIN_H

/*
 * ****************************************************************************************************
 * Includes
 * ****************************************************************************************************
*/

#include <stdint.h>

/*
 * ****************************************************************************************************
 * Macros
 * ****************************************************************************************************
*/

#define __IO                        volatile

/* As the HAL defines it with USE_FULL_ASSERT set, so the tests see a NULL
   argument stopped. The tests define assert_failed(). */
#define assert_param(expr)          ((expr) ? (void)0U : assert_failed((uint8_t *)__FILE__, __LINE__))

#define HAL_MAX_DELAY               0xFFFFFFFFU

#define MODIFY_REG(REG, CLEARMASK, SETMASK) ((REG) = (((REG) & (~(CLEARMASK))) | (SETMASK)))

#define TIM_EGR_UG                  (0x1UL << 0U)
#define TIM_CR2_MMS                 (0x7UL << 4U)
#define TIM_TRGO_UPDATE             (0x2UL << 4U)

#define __HAL_TIM_SET_PRESCALER(__HANDLE__, __PRESC__) ((__HANDLE__)->Instance->PSC = (__PRESC__))
#define __HAL_TIM_SET_AUTORELOAD(__HANDLE__, __AUTORELOAD__)                                          \
    ((__HANDLE__)->Instance->ARR = (__AUTORELOAD__))

#if defined(STUB_GPDMA)
#define DMA_CBR1_BNDT               0xFFFFUL
#define DMA_LINKEDLIST_CIRCULAR     0x81U
#define DMA_CTR1_SDW_LOG2           (0x3UL << 0U)
#define DMA_CTR1_DDW_LOG2           (0x3UL << 16U)
#define DMA_SRC_DATAWIDTH_BYTE      0x00000000U
#define DMA_SRC_DATAWIDTH_HALFWORD  (0x1UL << 0U)
#define DMA_SRC_DATAWIDTH_WORD      (0x2UL << 0U)
#define DMA_DEST_DATAWIDTH_BYTE     0x00000000U
#define DMA_DEST_DATAWIDTH_HALFWORD (0x1UL << 16U)
#define DMA_DEST_DATAWIDTH_WORD     (0x2UL << 16U)
#define DMA_CTR1_DINC               (0x1UL << 19U)
#define DMA_DINC_INCREMENTED        DMA_CTR1_DINC
#define DMA_CTR2_SWREQ              (0x1UL << 9U)
#define DMA_CTR2_DREQ               (0x1UL << 10U)
#define DMA_PERIPH_TO_MEMORY        0x00000000U
#define NODE_CTR1_DEFAULT_OFFSET    0x0000U
#define NODE_CTR2_DEFAULT_OFFSET    0x0001U
#define __HAL_DMA_GET_COUNTER(__HANDLE__) ((__HANDLE__)->Instance->CBR1 & DMA_CBR1_BNDT)
#else
#define DMA_CIRCULAR                (0x1UL << 5U)
#define DMA_NORMAL                  0x00000000U
#define DMA_PERIPH_TO_MEMORY        0x00000000U
#define DMA_MEMORY_TO_PERIPH        (0x1UL << 4U)
#define DMA_MINC_DISABLE            0x00000000U
#define DMA_MINC_ENABLE             (0x1UL << 7U)
#define DMA_PDATAALIGN_HALFWORD     (0x1UL << 8U)
#define DMA_PDATAALIGN_WORD         (0x2UL << 8U)
#define DMA_MDATAALIGN_HALFWORD     (0x1UL << 10U)
#define DMA_MDATAALIGN_WORD         (0x2UL << 10U)
#define __HAL_DMA_GET_COUNTER(__HANDLE__) ((__HANDLE__)->Instance->CNDTR)
#endif

/*
 * ****************************************************************************************************
 * Types
 * ****************************************************************************************************
*/

/*****************************************************************************************************/
/**
 * @brief What HAL functions return.
 */
typedef enum
{
    HAL_OK      = 0, /**< Done.    */
    HAL_ERROR   = 1, /**< Refused. */
    HAL_BUSY    = 2, /**< Busy.    */
    HAL_TIMEOUT = 3, /**< Late.    */

} HAL_StatusTypeDef;

#if defined(STUB_GPDMA)

/*****************************************************************************************************/
/**
 * @brief A GPDMA channel's counter.
 */
typedef struct
{
    __IO uint32_t CBR1; /**< Bytes left of the block. */

} DMA_Channel_TypeDef;

/*****************************************************************************************************/
/**
 * @brief One place of a linked list, with the registers it loads.
 */
typedef struct
{
    uint32_t LinkRegisters[8]; /**< CTR1 first, then CTR2. */

} DMA_NodeTypeDef;

/*****************************************************************************************************/
/**
 * @brief A linked list.
 */
typedef struct
{
    DMA_NodeTypeDef *Head; /**< Its first place. */

} DMA_QListTypeDef;

/*****************************************************************************************************/
/**
 * @brief A GPDMA channel, as CubeMX sets it up.
 */
typedef struct
{
    DMA_Channel_TypeDef *Instance;        /**< Its registers.                            */
    uint32_t            Mode;             /**< Normal, or a linked list that goes round. */
    DMA_QListTypeDef    *LinkedListQueue; /**< The list.                                 */

} DMA_HandleTypeDef;

#else

/*****************************************************************************************************/
/**
 * @brief A DMA channel's counter.
 */
typedef struct
{
    __IO uint32_t CNDTR; /**< Items left of the block. */

} DMA_Channel_TypeDef;

/*****************************************************************************************************/
/**
 * @brief A DMA's setup, as far as the library looks.
 */
typedef struct
{
    uint32_t Direction;           /**< To memory, or from it.        */
    uint32_t MemInc;              /**< The address in memory moves.  */
    uint32_t PeriphDataAlignment; /**< The width it reads.           */
    uint32_t MemDataAlignment;    /**< The width in memory.          */
    uint32_t Mode;                /**< Normal, or goes round.        */

} DMA_InitTypeDef;

/*****************************************************************************************************/
/**
 * @brief A DMA channel, as CubeMX sets it up.
 */
typedef struct
{
    DMA_Channel_TypeDef *Instance; /**< Its registers. */
    DMA_InitTypeDef     Init;      /**< Its setup.     */

} DMA_HandleTypeDef;

#endif

/*****************************************************************************************************/
/**
 * @brief The registers of a timer the library touches.
 */
typedef struct
{
    __IO uint32_t CR2; /**< Control, with what TRGO is.          */
    __IO uint32_t EGR; /**< Events: UG loads the prescaler.      */
    __IO uint32_t PSC; /**< The clock's divider, less one.       */
    __IO uint32_t ARR; /**< The period, less one.                */

} TIM_TypeDef;

/*****************************************************************************************************/
/**
 * @brief A timer, as CubeMX sets it up.
 */
typedef struct
{
    TIM_TypeDef *Instance; /**< Its registers. */

} TIM_HandleTypeDef;

/*****************************************************************************************************/
/**
 * @brief An ADC, as CubeMX sets it up.
 */
typedef struct
{
    DMA_HandleTypeDef *DMA_Handle; /**< The DMA linked to it. */

} ADC_HandleTypeDef;

/*
 * ****************************************************************************************************
 * Public function prototypes
 * ****************************************************************************************************
*/

/*****************************************************************************************************/
/**
 * @brief Where a failed assert_param lands. The tests define it.
 */
void assert_failed(uint8_t *file, uint32_t line);

/*****************************************************************************************************/
/**
 * @brief The ms since start up.
 */
uint32_t HAL_GetTick(void);

/*****************************************************************************************************/
/**
 * @brief Wait. osal calls it bare metal; pm and its tests do not.
 */
void HAL_Delay(uint32_t Delay);

/*****************************************************************************************************/
/**
 * @brief Start converting into memory, at each trigger. The length is in values on every family.
 */
HAL_StatusTypeDef HAL_ADC_Start_DMA(ADC_HandleTypeDef *hadc, uint32_t *pData, uint32_t Length);

/*****************************************************************************************************/
/**
 * @brief Stop converting.
 */
HAL_StatusTypeDef HAL_ADC_Stop_DMA(ADC_HandleTypeDef *hadc);

/*****************************************************************************************************/
/**
 * @brief Start a timer's counter.
 */
HAL_StatusTypeDef HAL_TIM_Base_Start(TIM_HandleTypeDef *htim);

/*****************************************************************************************************/
/**
 * @brief The exception running, 0 in thread mode. CMSIS core gives the real one; osal asks it.
 */
uint32_t __get_IPSR(void);

/*****************************************************************************************************/
/**
 * @brief PRIMASK, 1 while every interrupt is masked. osal's critical section reads it.
 */
uint32_t __get_PRIMASK(void);

/*****************************************************************************************************/
/**
 * @brief Set PRIMASK, as osal's critical section does on its way out.
 */
void __set_PRIMASK(uint32_t priMask);

/*****************************************************************************************************/
/**
 * @brief Mask every interrupt, as osal's critical section does on its way in.
 */
void __disable_irq(void);

#endif /* MAIN_H */
