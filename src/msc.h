// Yuna: USB drive mode (msc.c).
#pragma once
#include <stdint.h>
#include <stdbool.h>

typedef enum { MSC_YUNA = 0, MSC_WANTED, MSC_HOST, MSC_RELEASED } msc_owner_t;

msc_owner_t msc_owner(void);
void msc_grant(void);             // main loop, on MSC_WANTED: stop using the card, then call this
bool msc_take_released(void);     // main loop: true once when the computer let go (re-mount the card)
void msc_set_enabled(bool on);
bool msc_enabled(void);
bool msc_dirty(void);             // the computer wrote to the card during this session
void msc_counts(uint32_t* rd_blocks, uint32_t* wr_blocks, uint32_t* errors);
