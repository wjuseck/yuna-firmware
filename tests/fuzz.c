// libFuzzer target for everything that parses bytes from outside: the band bus (frames from other modules), pack
// manifests and update headers (files on the card), subtitle text. Byte 0 picks the parser.
//   clang -g -O1 -fsanitize=fuzzer,address,undefined -I../src fuzz.c ../src/ybus.c ../src/ypack.c ../src/yupd.c \
//         ../src/ytext.c ../src/fontaa.c ../src/font8x16.c ../src/monocypher.c ../src/monocypher-ed25519.c -lm -o fuzz
#include "ybus.h"
#include "ypack.h"
#include "yupd.h"
#include "ytext.h"
#include "ykey.h"
#include <string.h>
#include <stdlib.h>

static ybus_t bus;
static uint32_t now = 1000;
static bool present(const char* m, void* c) { return ybus_model_present((const ybus_t*)c, m); }

int LLVMFuzzerTestOneInput(const uint8_t* d, size_t n) {
  if (n < 1) return 0;
  const uint8_t sel = d[0] % 4; d++; n--;
  if (sel == 0) {                                   // a stream of bus frames: [id 4][len 1][data len] ...
    static bool init = false;
    if (!init) { const uint8_t uid[12] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12}; ybus_init(&bus, "YUNA", 4, 900, uid); init = true; }
    size_t i = 0;
    while (i + 5 <= n) {
      ybus_frame_t f; memcpy(&f.id, d + i, 4); f.len = d[i + 4] % 65; i += 5;
      size_t take = f.len; if (take > n - i) take = n - i;
      memset(f.data, 0, sizeof f.data); memcpy(f.data, d + i, take); i += take;
      now += d[i - 1 < n ? i - 1 : 0] % 300;
      ybus_rx(&bus, &f, now);
      ybus_tick(&bus, now);
      if (d[0] & 1) (void)ybus_floor_request(&bus, now); else ybus_floor_release(&bus, now);
      ybus_frame_t o; while (ybus_tx_pop(&bus, &o)) { if (o.len > 64) abort(); }
      ybus_pack_t miss[YBUS_MAX_INV]; const int k = ybus_missing(&bus, miss, YBUS_MAX_INV); if (k < 0 || k > YBUS_MAX_INV) abort();
      for (int p = 0; p < ybus_peer_count(&bus); p++) { const ybus_peer_t* pe = ybus_peer_at(&bus, p); if (!pe || pe->model[8] || pe->inv_n > YBUS_MAX_INV) abort(); }
    }
  } else if (sel == 1) {                            // a pack's record 0: the fuzz bytes laid over a valid-looking frame
    static uint8_t r[115200];
    memset(r, 0, sizeof r);
    r[0] = 'Y'; r[1] = 'L'; r[2] = 'N'; r[3] = '1'; r[4] = 1;
    memcpy(r + 4096, "YPM1", 4); r[4100] = 1; r[4102] = 232;
    memcpy(r + 4096 + 4, d, n < 115200 - 4100 ? n : 115200 - 4100);
    ypack_manifest_t m;
    if (!ypack_parse(r, sizeof r, "YUNA", &m)) {
      if (m.text_off && ((uint64_t)m.text_off + m.text_len > sizeof r || m.text_off < 8192)) abort();
      if (m.n_models > 4 || m.weight < 1 || m.weight > 100 || strlen(m.id) > 12) abort();
      (void)ypack_active(&m, present, &bus);
    }
  } else if (sel == 2) {                            // an update header (+ image)
    yupd_hdr_t h; uint8_t hs[64] = {0};
    if (yupd_parse(d, (uint32_t)n, YUNA_PUBKEY, &h) == YUPD_OK) abort();     // nobody forges a signature here
    (void)yupd_check_image(&h, hs, n >= 8 ? d : hs);
  } else {                                          // subtitle text
    static char store[4096]; static uint16_t off[64];
    const int c = yt_parse_lines((const char*)d, (int)n, store, sizeof store, off, 64);
    if (c < 0 || c > 64) abort();
    for (int i = 0; i < 64; i++) if (off[i]) { if (off[i] > sizeof store) abort(); char rows[24][YT_MAXCOLS + 1]; (void)yt_wrap(store + off[i] - 1, 19, rows, 24); }
  }
  return 0;
}
