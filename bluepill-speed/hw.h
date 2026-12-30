// SPDX-License-Identifier: GPL-3.0-or-later
//
// The registers used here: STM32F103 (RM0008), Cortex-M3 (Armv7-M manual) and
// a few undocumented ones of the MH2103A family.
#ifndef HW_H
#define HW_H

#include <stdint.h>

#define REG16(address) (*(volatile uint16_t *)(address))
#define REG32(address) (*(volatile uint32_t *)(address))

#define RCC_CR REG32(0x40021000u)
#define RCC_CR_HSION (1u << 0)
#define RCC_CR_HSIRDY (1u << 1)
#define RCC_CR_HSEON (1u << 16)
#define RCC_CR_HSERDY (1u << 17)
#define RCC_CR_HSEBYP (1u << 18)
#define RCC_CR_PLLON (1u << 24)
#define RCC_CR_PLLRDY (1u << 25)
#define RCC_CFGR REG32(0x40021004u)
#define RCC_CFGR_SW_MASK (3u << 0)
#define RCC_CFGR_SW_HSI 0u
#define RCC_CFGR_SW_HSE 1u
#define RCC_CFGR_SW_PLL 2u
#define RCC_CFGR_SWS_SHIFT 2
#define RCC_CFGR_PPRE1_SHIFT 8
#define RCC_CFGR_PPRE2_SHIFT 11
#define RCC_CFGR_PRESCALERS_MASK (0x3FFu << 4)
#define RCC_CFGR_PLLSRC_HSE (1u << 16)
#define RCC_CFGR_PLLXTPRE (1u << 17)
#define RCC_CFGR_PLLMUL_SHIFT 18
#define RCC_CFGR_PLLMUL_MASK (0xFu << 18)
#define RCC_APB2ENR REG32(0x40021018u)
#define RCC_APB2ENR_IOPAEN (1u << 2)
#define RCC_APB2ENR_IOPCEN (1u << 4)
#define RCC_APB2ENR_ADC1EN (1u << 9)
#define RCC_APB2ENR_TIM1EN (1u << 11)
#define RCC_APB2ENR_USART1EN (1u << 14)
#define RCC_APB1ENR REG32(0x4002101Cu)
#define RCC_APB1ENR_TIM2EN (1u << 0)
#define RCC_APB1ENR_BKPEN (1u << 27)
#define RCC_APB1ENR_PWREN (1u << 28)
#define RCC_BDCR REG32(0x40021020u)
#define RCC_BDCR_RTCSEL_LSI (2u << 8)
#define RCC_BDCR_RTCEN (1u << 15)
#define RCC_BDCR_BDRST (1u << 16)
#define RCC_CSR REG32(0x40021024u)
#define RCC_CSR_LSION (1u << 0)
#define RCC_CSR_LSIRDY (1u << 1)
#define RCC_CSR_RMVF (1u << 24)
#define RCC_CSR_PORRSTF (1u << 27)
#define RCC_CSR_IWDGRSTF (1u << 29)

#define FLASH_ACR REG32(0x40022000u)
// ST defines 0 to 2 wait states. 3 to 7 are reserved.
#define FLASH_ACR_LATENCY_MASK 7u
#define FLASH_ACR_PRFTBE (1u << 4)
#define FLASH_KEYR REG32(0x40022004u)
#define FLASH_KEY1 0x45670123u
#define FLASH_KEY2 0xCDEF89ABu
#define FLASH_SR REG32(0x4002200Cu)
#define FLASH_SR_BSY (1u << 0)
// Programming error and write protection error.
#define FLASH_SR_ERRORS (1u << 2 | 1u << 4)
#define FLASH_SR_EOP (1u << 5)
#define FLASH_CR REG32(0x40022010u)
#define FLASH_CR_PG (1u << 0)
#define FLASH_CR_PER (1u << 1)
#define FLASH_CR_STRT (1u << 6)
#define FLASH_CR_LOCK (1u << 7)
#define FLASH_AR REG32(0x40022014u)
#define FLASH_SIZE_KB REG16(0x1FFFF7E0u)

#define GPIOA_CRH REG32(0x40010804u)
#define GPIOC_CRH REG32(0x40011004u)
#define GPIOC_BSRR REG32(0x40011010u)

#define USART1_SR REG32(0x40013800u)
#define USART1_DR REG32(0x40013804u)
#define USART1_BRR REG32(0x40013808u)
#define USART1_CR1 REG32(0x4001380Cu)
#define USART_SR_TC (1u << 6)
#define USART_SR_TXE (1u << 7)
#define USART_CR1_TE (1u << 3)
#define USART_CR1_UE (1u << 13)

#define TIM1_BASE 0x40012C00u
#define TIM2_BASE 0x40000000u
#define TIM_CR1(base) REG32((base) + 0x00u)
#define TIM_CR1_CEN 1u
#define TIM_EGR(base) REG32((base) + 0x14u)
#define TIM_EGR_UG 1u
#define TIM_CNT(base) REG32((base) + 0x24u)
#define TIM_PSC(base) REG32((base) + 0x28u)
#define TIM_ARR(base) REG32((base) + 0x2Cu)

#define ADC1_SR REG32(0x40012400u)
#define ADC_SR_EOC (1u << 1)
#define ADC1_CR2 REG32(0x40012408u)
#define ADC_CR2_ADON (1u << 0)
#define ADC_CR2_CAL (1u << 2)
#define ADC_CR2_RSTCAL (1u << 3)
#define ADC_CR2_SOFTWARE_TRIGGER (7u << 17 | 1u << 20)
#define ADC_CR2_SWSTART (1u << 22)
#define ADC_CR2_TSVREFE (1u << 23)
#define ADC1_SMPR1 REG32(0x4001240Cu)
// Longest sampling time (239.5 cycles) for channels 16 and 17.
#define ADC_SMPR1_SLOW_INTERNAL (7u << 18 | 7u << 21)
#define ADC1_SQR3 REG32(0x40012434u)
#define ADC1_DR REG32(0x4001244Cu)
#define ADC_CHANNEL_TEMPERATURE 16u
#define ADC_CHANNEL_REFERENCE 17u

#define PWR_CR REG32(0x40007000u)
#define PWR_CR_DBP (1u << 8)

// Backup register: keeps its value during a reset, independent of the RAM.
#define BKP_DR1 REG32(0x40006C04u)

#define RTC_CRL REG32(0x40002804u)
#define RTC_CRL_RSF (1u << 3)
#define RTC_CRL_CNF (1u << 4)
#define RTC_CRL_RTOFF (1u << 5)
#define RTC_PRLH REG32(0x40002808u)
#define RTC_PRLL REG32(0x4000280Cu)
#define RTC_CNTH REG32(0x40002818u)
#define RTC_CNTL REG32(0x4000281Cu)

#define IWDG_KR REG32(0x40003000u)
#define IWDG_KR_UNLOCK 0x5555u
#define IWDG_KR_FEED 0xAAAAu
#define IWDG_KR_START 0xCCCCu
#define IWDG_PR REG32(0x40003004u)
#define IWDG_PR_DIV128 5u
#define IWDG_RLR REG32(0x40003008u)
#define IWDG_RLR_MAX 0xFFFu
#define IWDG_SR REG32(0x4000300Cu)

#define DEMCR REG32(0xE000EDFCu)
#define DEMCR_VC_CORERESET (1u << 0)
#define DEMCR_TRCENA (1u << 24)
#define DWT_CTRL REG32(0xE0001000u)
#define DWT_CTRL_CYCCNTENA 1u
#define DWT_CYCCNT REG32(0xE0001004u)
#define SCB_AIRCR REG32(0xE000ED0Cu)
#define SCB_AIRCR_RESET 0x05FA0004u

// ST's boot loader and a few values that differ from chip to chip. Only used to
// recognise the MH2103A family. Same range as "boot ROM" in bluepill-id.
#define SYSTEM_ROM_ADDRESS 0x1FFFF000u
#define SYSTEM_ROM_CRC_BYTES 0x7D0u

// Known chip of the MH2103A family only, from
// github.com/Saco-de-patatas/2514F062-Template.
#define MH2103A_ROM_CRC 0xF95C9F8Bu
#define MH2103A_RCC_SYSCFG REG32(0x400210F0u)
#define MH2103A_SYSCFG_LOCK REG32(0x40016C00u)
#define MH2103A_KEY1 0xA8561D89u
#define MH2103A_KEY2 0x308684D1u
#define MH2103A_KEY3 0xD9A25E3Au
#define MH2103A_FLASH_LOCK REG32(0x4002228Cu)
#define MH2103A_FLASH_KEY 0xA5A5A5A5u
// Address of a pointer to the clock routine in the chip's own ROM.
#define MH2103A_SET_CLOCK_POINTER REG32(0x1FFFD014u)
#define MH2103A_FLASH_DIV1 0u
#define MH2103A_FLASH_DIV2 1u
#define MH2103A_FLASH_DIV1_MAX_HZ 106000000u
// Selects the multipliers 17 to 32.
#define MH2103A_CFGR_PLL_HIGH (1u << 27)

#endif
