// lines.c: the spoken lines (LINE1-3.BIN) and line packs (*.YPK). Kept free of hardware headers so the host tests
// (tests/lines_test.c) compile the real file.
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "face.h"
#include "ypack.h"
#include "ybus.h"

#define MAX_LINES    600
#define PK_BASE      MAX_LINES                // pack line k of all packs is "line" PK_BASE + k
#define MAX_PK_LINES 400
typedef struct { uint32_t start; uint16_t n; uint8_t clip; } line_t;
typedef struct { ypack_manifest_t m; uint16_t first, n; int16_t last; uint8_t clip; } pack_t;
extern line_t lines[MAX_LINES];
extern int n_lines, n_slots, cur_line;
extern uint8_t lines_bad;                     // bit k = LINE(k+1).BIN on the card but unusable
extern pack_t packs[MAX_PACKS];
extern int n_packs_ok, n_pk_lines;
extern char pk_sub_store[16384];
extern uint16_t pk_sub_off[MAX_PK_LINES];
void load_lines(void);
void load_packs(void);
int line_pick(void);
int pack_line_pick(void);
const line_t* line_at(int i);
bool model_on_bus(const char* model, void* ctx);
int pack_active_count(void);


// from the rest of the application
extern uint8_t* const vb[];                   // frame buffers (player.c): record 0 of each LINE file is read into vb[0]
uint32_t rnd(void);                           // director.c
