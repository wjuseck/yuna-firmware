// Host mock of the bits of board.h / the STM32 HAL that settings.c uses. The flash is a 2 MB mmap at 0x08000000
// (tests/settings_sim.c), with NOR rules: a program only clears bits, an erase sets a sector to 0xFF.
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#define FLASH_BANK_1 1u
#define FLASH_BANK_2 2u
#define FLASH_TYPEERASE_SECTORS 0u
#define FLASH_VOLTAGE_RANGE_3 0u
#define FLASH_TYPEPROGRAM_FLASHWORD 1u
typedef enum { HAL_OK = 0, HAL_ERROR = 1 } HAL_StatusTypeDef;
typedef struct { uint32_t TypeErase, Banks, Sector, NbSectors, VoltageRange; } FLASH_EraseInitTypeDef;
HAL_StatusTypeDef HAL_FLASH_Unlock(void);
HAL_StatusTypeDef HAL_FLASH_Lock(void);
HAL_StatusTypeDef HAL_FLASHEx_Erase(FLASH_EraseInitTypeDef* e, uint32_t* bad);
HAL_StatusTypeDef HAL_FLASH_Program(uint32_t type, uint32_t addr, uintptr_t data);
static inline void SCB_InvalidateDCache_by_Addr(uint32_t* a, int32_t n) { (void)a; (void)n; }
typedef struct { volatile uint32_t SR1, CCR1, CR1, KEYR1, ECC_FA1, SR2, CCR2, CR2, KEYR2, ECC_FA2; } FLASH_TypeDef;
extern FLASH_TypeDef g_flash_regs;
#define FLASH (&g_flash_regs)
#define FLASH_SR_DBECCERR (1u << 26)
#define FLASH_SR_QW (1u << 2)
#define FLASH_SR_BSY (1u << 0)
#define FLASH_ECC_FA_FAIL_ECC_ADDR 0x7FFFu
#define FLASH_CCR_CLR_DBECCERR (1u << 26)
#define FLASH_CCR_CLR_SNECCERR (1u << 25)
#define FLASH_CR_LOCK (1u << 0)
#define FLASH_CR_SNB (7u << 8)
#define FLASH_CR_SNB_Pos 8
#define FLASH_CR_PSIZE (3u << 4)
#define FLASH_CR_PSIZE_1 (2u << 4)
#define FLASH_CR_SER (1u << 2)
#define FLASH_CR_START (1u << 7)
