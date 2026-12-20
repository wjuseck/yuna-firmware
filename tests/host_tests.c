// Host tests for the v0.9.0 pure-logic modules: yupd (update file + trial/rollback), ybus (band bus), ypack (packs).
//   make -C tests   (see tests/Makefile)
#include "yupd.h"
#include "ybus.h"
#include "ypack.h"
#include "monocypher-ed25519.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails = 0, checks = 0;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

static void wr16(uint8_t* p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void wr32(uint8_t* p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); }

// ───────────────────────── yupd ─────────────────────────
static uint8_t sk[64], pk[32], sk2[64], pk2[32];

static void make_image(uint8_t* img, uint32_t n) {
  for (uint32_t i = 0; i < n; i++) img[i] = (uint8_t)(i * 31 + 7);
  wr32(img, 0x20020000u);                  // initial SP = top of DTCM
  wr32(img + 4, 0x08000000u + 0x2C1u);     // reset handler, Thumb bit
}
static void make_upd(uint8_t* f, const uint8_t* img, uint32_t n, uint32_t ver, const uint8_t* s, const uint8_t* p) {
  memset(f, 0, YUPD_HDR_LEN);
  wr32(f, YUPD_MAGIC); wr16(f + 4, 1); wr16(f + 6, 512);
  memcpy(f + 8, "YUNA", 4); wr16(f + 16, 4); wr32(f + 20, ver); wr32(f + 24, n); wr32(f + 28, 0x08000000u);
  wr32(f + 32, p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24);
  crypto_sha512(f + 40, img, n);
  crypto_ed25519_sign(f + 448, s, f, 448);
  memcpy(f + 512, img, n);
}
static void resign(uint8_t* f) { crypto_ed25519_sign(f + 448, sk, f, 448); }

static void test_yupd(void) {
  uint8_t seed[32]; for (int i = 0; i < 32; i++) seed[i] = (uint8_t)(i + 1);
  crypto_ed25519_key_pair(sk, pk, seed);
  for (int i = 0; i < 32; i++) seed[i] = (uint8_t)(0xA0 + i);
  crypto_ed25519_key_pair(sk2, pk2, seed);

  const uint32_t n = 166000;
  uint8_t* img = malloc(n); uint8_t* f = malloc(512 + n);
  make_image(img, n); make_upd(f, img, n, 900, sk, pk);
  yupd_hdr_t h;
  CHECK(yupd_parse(f, 512 + n, pk, &h) == YUPD_OK);
  CHECK(h.fw_version == 900 && h.image_size == n && !strcmp(h.product, "YUNA"));
  uint8_t hs[64]; crypto_sha512(hs, f + 512, n);
  CHECK(yupd_check_image(&h, hs, f + 512) == YUPD_OK);
  CHECK(yupd_should_install(&h, 822, 0) == YUPD_OK);
  CHECK(yupd_should_install(&h, 900, 0) == YUPD_E_OLD);
  CHECK(yupd_should_install(&h, 901, 0) == YUPD_E_OLD);
  CHECK(yupd_should_install(&h, 822, 900) == YUPD_E_FAILED_BEFORE);
  CHECK(yupd_should_install(&h, 822, 850) == YUPD_OK);

  CHECK(yupd_parse(f, 511, pk, &h) == YUPD_E_SHORT);
  CHECK(yupd_parse(NULL, 0, pk, &h) == YUPD_E_SHORT);
  uint8_t* g = malloc(512 + n);
  #define MUT(stmt, expect) do { memcpy(g, f, 512 + n); stmt; CHECK(yupd_parse(g, 512 + n, pk, &h) == (expect)); } while (0)
  MUT(g[0] ^= 1, YUPD_E_MAGIC);
  MUT((wr16(g + 4, 2), resign(g)), YUPD_E_HDRVER);
  MUT((wr16(g + 6, 256), resign(g)), YUPD_E_HDRVER);
  MUT((memcpy(g + 8, "SNARIEL", 7), resign(g)), YUPD_E_PRODUCT);
  MUT((g[12] = 'X', resign(g)), YUPD_E_PRODUCT);           // "YUNAX" must not pass as "YUNA"
  MUT((wr16(g + 16, 3), resign(g)), YUPD_E_HW);
  MUT((wr32(g + 24, 0), resign(g)), YUPD_E_SIZE);
  MUT((wr32(g + 24, YUPD_MAX_IMAGE + 1), resign(g)), YUPD_E_SIZE);
  MUT((wr32(g + 28, 0x08100000u), resign(g)), YUPD_E_ADDR);
  MUT(wr32(g + 32, 0x12345678u), YUPD_E_KEY);
  MUT(g[20] ^= 1, YUPD_E_SIG);                             // version changed after signing
  MUT(g[40] ^= 1, YUPD_E_SIG);                             // hash changed after signing
  MUT(g[300] = 1, YUPD_E_SIG);                             // a reserved byte changed after signing
  MUT(g[448] ^= 1, YUPD_E_SIG);                            // signature damaged
  MUT(g[511] ^= 0x55, YUPD_E_SIG);                         // last byte of the signature
  // signed by another key (key id faked to match): refused by the signature
  memcpy(g, f, 512 + n); crypto_ed25519_sign(g + 448, sk2, g, 448); CHECK(yupd_parse(g, 512 + n, pk, &h) == YUPD_E_SIG);
  // a file properly signed with the other key: refused by key id
  make_upd(g, img, n, 900, sk2, pk2); CHECK(yupd_parse(g, 512 + n, pk, &h) == YUPD_E_KEY);
  CHECK(yupd_parse(g, 512 + n, pk2, &h) == YUPD_OK);

  // image tampered after signing: header parses, hash check catches it
  memcpy(g, f, 512 + n); g[512 + 1000] ^= 0x80;
  CHECK(yupd_parse(g, 512 + n, pk, &h) == YUPD_OK);
  crypto_sha512(hs, g + 512, n); CHECK(yupd_check_image(&h, hs, g + 512) == YUPD_E_HASH);
  // bad vector tables (properly signed, so only the vector check can stop them)
  uint8_t* bad = malloc(n);
  struct { uint32_t sp, pc; } vec[] = {{0x00000000u, 0x080002C1u}, {0x20020001u, 0x080002C1u}, {0x20020000u, 0x080002C0u},
                                       {0x20020000u, 0x08100001u}, {0x20020000u, 0x00000001u}, {0x30000000u, 0x080002C1u}};
  for (unsigned k = 0; k < sizeof vec / sizeof vec[0]; k++) {
    make_image(bad, n); wr32(bad, vec[k].sp); wr32(bad + 4, vec[k].pc);
    make_upd(g, bad, n, 900, sk, pk);
    CHECK(yupd_parse(g, 512 + n, pk, &h) == YUPD_OK);
    crypto_sha512(hs, g + 512, n); CHECK(yupd_check_image(&h, hs, g + 512) == YUPD_E_VECTORS);
  }
  make_image(bad, n); wr32(bad, 0x24080000u); make_upd(g, bad, n, 900, sk, pk);   // AXI top: allowed
  yupd_parse(g, 512 + n, pk, &h); crypto_sha512(hs, g + 512, n); CHECK(yupd_check_image(&h, hs, g + 512) == YUPD_OK);

  char vs[16]; yupd_ver_str(900, vs); CHECK(!strcmp(vs, "0.9.0"));
  yupd_ver_str(1000, vs); CHECK(!strcmp(vs, "1.0.0")); yupd_ver_str(822, vs); CHECK(!strcmp(vs, "0.8.22"));
  free(img); free(f); free(g); free(bad);

  // ── trial / rollback ──
  yupd_state_t s = {0}, nx;
  CHECK(yupd_boot_decide(&s, 822, &nx) == YBOOT_NORMAL && !memcmp(&s, &nx, sizeof s));
  // happy path: arm 900, boot as 900 once, confirm
  yupd_arm(&s, 900, &nx); s = nx; CHECK(s.pending == 900 && s.tries == 0 && s.attempts == ((900u << 8) | 1));
  CHECK(yupd_boot_decide(&s, 900, &nx) == YBOOT_TRIAL && nx.tries == 1); s = nx;
  yupd_confirm(&s, &nx); s = nx; CHECK(s.pending == 0 && s.tries == 0 && s.attempts == 0 && s.failed == 0);
  CHECK(yupd_boot_decide(&s, 900, &nx) == YBOOT_NORMAL);
  // crash loop: 3 trial boots, the 4th rolls back and remembers the failure
  s = (yupd_state_t){0}; yupd_arm(&s, 901, &nx); s = nx;
  for (int i = 1; i <= 3; i++) { CHECK(yupd_boot_decide(&s, 901, &nx) == YBOOT_TRIAL && nx.tries == (uint32_t)i); s = nx; }
  CHECK(yupd_boot_decide(&s, 901, &nx) == YBOOT_ROLLBACK && nx.failed == 901 && nx.pending == 0); s = nx;
  CHECK(yupd_boot_decide(&s, 900, &nx) == YBOOT_NORMAL);           // the old image boots normally after the swap back
  { yupd_hdr_t hh = {0}; hh.fw_version = 901; CHECK(yupd_should_install(&hh, 900, s.failed) == YUPD_E_FAILED_BEFORE);
    hh.fw_version = 902; CHECK(yupd_should_install(&hh, 900, s.failed) == YUPD_OK); }
  // swap never happened: pending cleared, retried once more, then given up on
  s = (yupd_state_t){0}; yupd_arm(&s, 905, &nx); s = nx;
  CHECK(yupd_boot_decide(&s, 900, &nx) == YBOOT_NOT_SWAPPED && nx.pending == 0 && nx.failed == 0); s = nx;
  yupd_arm(&s, 905, &nx); s = nx; CHECK((s.attempts & 0xFF) == 2);
  CHECK(yupd_boot_decide(&s, 900, &nx) == YBOOT_NOT_SWAPPED && nx.failed == 905); s = nx;
  // a different version resets the attempt count
  yupd_arm(&s, 906, &nx); CHECK((nx.attempts & 0xFF) == 1 && (nx.attempts >> 8) == 906);
}

// ───────────────────────── ybus: simulated bus ─────────────────────────
#define NN 4
static ybus_t node[NN];
static uint32_t rng = 12345;
static uint32_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }
static int loss_pct = 0;
static bool connected[NN];
static uint32_t frames_sent = 0;

static void bus_step(uint32_t now) {
  for (int i = 0; i < NN; i++) if (connected[i]) ybus_tick(&node[i], now);
  // CAN arbitration: each "slot" the lowest id among the heads wins; everyone else hears it
  for (int round = 0; round < 64; round++) {
    int best = -1; ybus_frame_t bf;
    for (int i = 0; i < NN; i++) {
      if (!connected[i] || !node[i].tx_n) continue;
      const ybus_frame_t* h = &node[i].txq[node[i].tx_head];
      if (best < 0 || h->id < bf.id) { best = i; bf = *h; }
    }
    if (best < 0) break;
    ybus_frame_t f; ybus_tx_pop(&node[best], &f); frames_sent++;
    for (int i = 0; i < NN; i++) if (i != best && connected[i] && (int)(rnd() % 100) >= loss_pct) ybus_rx(&node[i], &f, now);
  }
}

static void init_nodes(void) {
  const char* models[NN] = {"YUNA", "SNARIEL", "DROME", "YUNA"};
  for (int i = 0; i < NN; i++) {
    uint8_t uid[12]; for (int k = 0; k < 12; k++) uid[k] = (uint8_t)(i * 17 + k * 3 + 1);
    ybus_init(&node[i], models[i], 4, 900, uid); connected[i] = true;
  }
}

static void test_ybus_basics(void) {
  CHECK(ybus_dlc_len(0) == 0 && ybus_dlc_len(8) == 8 && ybus_dlc_len(9) == 12 && ybus_dlc_len(42) == 48 && ybus_dlc_len(64) == 64 && ybus_dlc_len(65) == 64);
  init_nodes();
  // alone: the floor is granted at once, nothing waits
  for (int i = 1; i < NN; i++) connected[i] = false;
  CHECK(ybus_floor_request(&node[0], 10) == YFL_MINE);
  ybus_floor_release(&node[0], 20);
  CHECK(ybus_floor_request(&node[0], 25) == YFL_MINE);              // no backoff when alone
  ybus_floor_release(&node[0], 30);
  // a chain of all four: everybody learns everybody
  for (int i = 0; i < NN; i++) connected[i] = true;
  for (uint32_t t = 100; t < 3000; t++) bus_step(t);
  for (int i = 0; i < NN; i++) CHECK(ybus_peer_count(&node[i]) == NN - 1);
  CHECK(ybus_model_present(&node[0], "SNARIEL") && ybus_model_present(&node[0], "DROME") && ybus_model_present(&node[0], "YUNA"));
  CHECK(!ybus_model_present(&node[1], "SNARIEL"));                 // only others count
  CHECK(!ybus_model_present(&node[0], "SNAR"));                    // exact names only
  // unplug DROME: everyone notices within the TTL
  connected[2] = false;
  for (uint32_t t = 3000; t < 3000 + YBUS_PEER_TTL_MS + 1200; t++) bus_step(t);
  CHECK(ybus_peer_count(&node[0]) == 2 && !ybus_model_present(&node[0], "DROME"));
  connected[2] = true;
  for (uint32_t t = 8000; t < 10000; t++) bus_step(t);
  CHECK(ybus_peer_count(&node[0]) == 3 && node[0].joins == 4 && node[0].leaves == 1);
}

// Floor: random talkers, lossy bus. Invariant: two modules are never both MINE for longer than the conflict window.
static void test_ybus_floor(int loss) {
  init_nodes(); loss_pct = loss;
  uint32_t t = 0;
  for (; t < 3000; t++) bus_step(t);
  int talking_until[NN] = {0}; bool want[NN] = {0}; uint32_t want_t[NN] = {0};
  int spoke[NN] = {0}, overlap_ms = 0, max_overlap = 0, cur_overlap = 0, lost = 0;
  for (; t < 300000; t++) {
    bus_step(t);
    int mine = 0;
    for (int i = 0; i < NN; i++) {
      ybus_t* b = &node[i];
      if (talking_until[i]) {
        if (ybus_floor_lost(b)) { talking_until[i] = 0; lost++; ybus_floor_release(b, t); continue; }
        if ((int)t >= talking_until[i]) { talking_until[i] = 0; ybus_floor_release(b, t); }
        else mine++;
        continue;
      }
      if (!want[i] && rnd() % 4000 == 0) { want[i] = true; want_t[i] = t; }
      if (want[i]) {
        if (ybus_floor_request(b, t) == YFL_MINE) { want[i] = false; spoke[i]++; talking_until[i] = (int)t + 1500 + (int)(rnd() % 2500); }
        else if (t - want_t[i] > 15000) { want[i] = false; ybus_floor_release(b, t); }   // give up, like the director does
      }
    }
    if (mine > 1) { overlap_ms++; cur_overlap++; if (cur_overlap > max_overlap) max_overlap = cur_overlap; } else cur_overlap = 0;
  }
  printf("  floor, %d%% loss: turns %d/%d/%d/%d, overlap %d ms total (longest %d ms), %d lost to conflicts, %u frames\n",
         loss, spoke[0], spoke[1], spoke[2], spoke[3], overlap_ms, max_overlap, lost, frames_sent);
  for (int i = 0; i < NN; i++) CHECK(spoke[i] > 5);                // everyone gets turns
  if (loss == 0) CHECK(overlap_ms == 0);                           // a clean bus never double-books
  else CHECK(max_overlap <= (int)(YBUS_HELD_MS * 3));              // lost frames: resolved within a few HELD periods
  loss_pct = 0; frames_sent = 0;
}

static void test_ybus_holder_vanishes(void) {
  init_nodes();
  uint32_t t = 0; for (; t < 3000; t++) bus_step(t);
  while (ybus_floor_request(&node[1], t) != YFL_MINE) { bus_step(t); t++; }
  for (uint32_t e = t + 500; t < e; t++) bus_step(t);
  CHECK(ybus_floor_request(&node[0], t) == YFL_WAITING);
  connected[1] = false;                                            // SNARIEL unplugged mid-sentence
  uint32_t t0 = t; bool got = false;
  for (; t < t0 + 3000 && !got; t++) { bus_step(t); got = ybus_floor_request(&node[0], t) == YFL_MINE; }
  CHECK(got && t - t0 <= YBUS_FLOOR_TTL + YBUS_CLAIM_MS + 50);
}

static void test_ybus_inventory(void) {
  init_nodes();
  ybus_pack_t a[2] = {{"SNAR-YUNA", 3, 40, 1}, {"BAND-INTRO", 1, 25, 1}};
  ybus_pack_t mine[1] = {{"SNAR-YUNA", 2, 38, 1}};
  ybus_set_inventory(&node[1], a, 2);
  ybus_set_inventory(&node[0], mine, 1);
  uint32_t t = 0; for (; t < 8000; t++) bus_step(t);
  ybus_pack_t miss[8]; int n = ybus_missing(&node[0], miss, 8);
  CHECK(n == 2);
  bool v3 = false, intro = false;
  for (int i = 0; i < n; i++) { if (!strcmp(miss[i].id, "SNAR-YUNA") && miss[i].version == 3) v3 = true; if (!strcmp(miss[i].id, "BAND-INTRO")) intro = true; }
  CHECK(v3 && intro);
  // node 1 changes its inventory: the others re-fetch it
  ybus_pack_t b2[1] = {{"BAND-INTRO", 1, 25, 1}};
  ybus_set_inventory(&node[1], b2, 1);
  for (; t < 14000; t++) bus_step(t);
  n = ybus_missing(&node[0], miss, 8);
  CHECK(n == 1 && !strcmp(miss[0].id, "BAND-INTRO"));
  // two peers offering the same pack at different versions: only the newest is listed
  ybus_pack_t c[1] = {{"BAND-INTRO", 4, 25, 1}};
  ybus_set_inventory(&node[2], c, 1);
  for (; t < 20000; t++) bus_step(t);
  n = ybus_missing(&node[0], miss, 8);
  CHECK(n == 1 && miss[0].version == 4);
  CHECK(ybus_inv_hash(NULL, 0) == 0 && ybus_inv_hash(a, 2) != ybus_inv_hash(b2, 1));
}

static void test_ybus_robustness(void) {
  init_nodes();
  ybus_frame_t f;
  // future major version, unknown type, truncated body, mismatched type, nonsense lengths: all ignored, nothing joins
  uint8_t bodies[][8] = {{2, 0, YB_HELLO, 38}, {1, 0, 0x7F, 0}, {1, 0, YB_HELLO, 10}, {1, 0, YB_FLOOR, 60}};
  for (unsigned k = 0; k < 4; k++) {
    memset(&f, 0, sizeof f); f.id = (4u << 26) | ((uint32_t)bodies[k][2] << 18) | 0x4444; f.len = 64;
    memcpy(f.data, bodies[k], 4); ybus_rx(&node[0], &f, 10);
  }
  memset(&f, 0, sizeof f); f.id = (4u << 26) | (YB_FLOOR << 18) | 0x4444; f.len = 3; ybus_rx(&node[0], &f, 10);
  memset(&f, 0, sizeof f); f.id = (4u << 26) | (YB_HELLO << 18) | 0x4444; f.len = 64; f.data[0] = 1; f.data[2] = YB_FLOOR; f.data[3] = 4;
  ybus_rx(&node[0], &f, 10);                                        // type in id and payload disagree
  CHECK(ybus_peer_count(&node[0]) == 0 && node[0].bad_frames >= 3);
  // a newer firmware's HELLO with extra trailing fields is still understood
  memset(&f, 0, sizeof f); f.id = (4u << 26) | (YB_HELLO << 18) | 0x4444; f.len = 64;
  f.data[0] = 1; f.data[1] = 7; f.data[2] = YB_HELLO; f.data[3] = 60;
  memcpy(f.data + 4, "SNARIEL", 7); f.data[4 + 14] = 0x99; ybus_rx(&node[0], &f, 20);
  CHECK(ybus_peer_count(&node[0]) == 1 && ybus_model_present(&node[0], "SNARIEL"));
  // random garbage: no crash, no roster corruption beyond YBUS_MAX_PEERS
  for (int k = 0; k < 200000; k++) {
    memset(&f, 0, sizeof f); f.id = rnd() & 0x1FFFFFFF; f.len = (uint8_t)(rnd() % 70);
    for (int i = 0; i < 64; i++) f.data[i] = (uint8_t)rnd();
    if (k & 1) { f.data[0] = 1; f.data[2] = (uint8_t)((f.id >> 18) & 0xFF); }
    ybus_rx(&node[0], &f, 30 + (uint32_t)k / 100);
    if (k % 97 == 0) ybus_tick(&node[0], 30 + (uint32_t)k / 100);
    ybus_frame_t o; while (ybus_tx_pop(&node[0], &o)) {}
  }
  CHECK(ybus_peer_count(&node[0]) <= YBUS_MAX_PEERS);
  // short-id collision: the larger UID moves
  init_nodes();
  node[1].sid = node[0].sid;                                       // force a clash
  uint32_t t = 0; for (; t < 4000; t++) bus_step(t);
  CHECK(node[0].sid != node[1].sid && node[0].sid_rehash + node[1].sid_rehash == 1);
  CHECK(ybus_peer_count(&node[0]) == 3 && ybus_peer_count(&node[1]) == 3);
}

// ───────────────────────── ypack ─────────────────────────
static uint8_t rec0[YPACK_RECORD0_LEN];
static void make_pack(uint8_t cond, uint8_t nm, const char* m0, const char* m1) {
  memset(rec0, 0, sizeof rec0);
  wr32(rec0, 0x314E4C59u); wr32(rec0 + 4, 12);
  uint8_t* p = rec0 + YPACK_MANIFEST_OFF;
  wr32(p, YPACK_MAGIC); wr16(p + 4, 1); wr16(p + 6, 232);
  memcpy(p + 8, "SNAR-YUNA", 9); wr32(p + 20, 3); memcpy(p + 24, "YUNA", 4);
  p[32] = 1; p[33] = cond; p[34] = nm; p[35] = 30;
  if (m0) memcpy(p + 36, m0, strlen(m0));
  if (m1) memcpy(p + 44, m1, strlen(m1));
  memcpy(p + 68, "Yuna meets Snariel", 18);
  wr32(p + 96, 8192); wr32(p + 100, 100);
}
static bool pres_snar(const char* m, void* c) { (void)c; return !strcmp(m, "SNARIEL"); }
static bool pres_none(const char* m, void* c) { (void)m; (void)c; return false; }
static bool pres_all(const char* m, void* c) { (void)m; (void)c; return true; }

static void test_ypack(void) {
  ypack_manifest_t m;
  make_pack(YPK_ANY, 1, "SNARIEL", 0);
  CHECK(ypack_parse(rec0, sizeof rec0, "YUNA", &m) == NULL);
  CHECK(!strcmp(m.id, "SNAR-YUNA") && m.version == 3 && m.weight == 30 && !strcmp(m.models[0], "SNARIEL") && !strcmp(m.title, "Yuna meets Snariel"));
  CHECK(ypack_active(&m, pres_snar, 0) && !ypack_active(&m, pres_none, 0));
  CHECK(ypack_parse(rec0, sizeof rec0, "SNARIEL", &m) != NULL);   // pack for another module
  make_pack(YPK_ALL, 2, "SNARIEL", "DROME");
  CHECK(ypack_parse(rec0, sizeof rec0, "YUNA", &m) == NULL);
  CHECK(!ypack_active(&m, pres_snar, 0) && ypack_active(&m, pres_all, 0));
  make_pack(YPK_ALWAYS, 0, 0, 0);
  CHECK(ypack_parse(rec0, sizeof rec0, "YUNA", &m) == NULL && ypack_active(&m, pres_none, 0));
  #define PBAD(stmt) do { make_pack(YPK_ANY, 1, "SNARIEL", 0); stmt; CHECK(ypack_parse(rec0, sizeof rec0, "YUNA", &m) != NULL); } while (0)
  PBAD(rec0[0] = 0);
  PBAD(rec0[YPACK_MANIFEST_OFF] = 0);
  PBAD(wr16(rec0 + YPACK_MANIFEST_OFF + 4, 2));
  PBAD(wr16(rec0 + YPACK_MANIFEST_OFF + 6, 100));
  PBAD(memset(rec0 + YPACK_MANIFEST_OFF + 8, 0, 12));
  PBAD(rec0[YPACK_MANIFEST_OFF + 10] = 0x01);                      // control char in the id
  PBAD(rec0[YPACK_MANIFEST_OFF + 18] = 'Z');                       // text after the terminator
  PBAD(rec0[YPACK_MANIFEST_OFF + 32] = 2);
  PBAD(rec0[YPACK_MANIFEST_OFF + 33] = 3);
  PBAD(rec0[YPACK_MANIFEST_OFF + 34] = 5);
  PBAD(rec0[YPACK_MANIFEST_OFF + 34] = 0);                         // condition with no models
  PBAD(rec0[YPACK_MANIFEST_OFF + 35] = 0);
  PBAD(rec0[YPACK_MANIFEST_OFF + 35] = 101);
  PBAD(wr32(rec0 + YPACK_MANIFEST_OFF + 96, 100));                 // text inside the index/manifest area
  PBAD(wr32(rec0 + YPACK_MANIFEST_OFF + 100, YPACK_RECORD0_LEN));  // text runs past record 0
  PBAD(wr32(rec0 + YPACK_MANIFEST_OFF + 96, 0xFFFFFFF0u));
  PBAD(wr32(rec0 + 4, 0));
  PBAD(wr32(rec0 + 4, 600));                                       // index would overlap the manifest
  PBAD(wr32(rec0 + 4, 0x40000000u));                               // overflow attempt
  CHECK(ypack_parse(rec0, 100, "YUNA", &m) != NULL);
  // fuzz the manifest region: never crashes, never accepts a text range outside record 0
  for (int k = 0; k < 300000; k++) {
    make_pack(YPK_ANY, 1, "SNARIEL", 0);
    for (int j = 0; j < 4; j++) rec0[YPACK_MANIFEST_OFF + rnd() % 240] = (uint8_t)rnd();
    if (k & 1) wr32(rec0 + 4, rnd() % 700);
    if (ypack_parse(rec0, sizeof rec0, "YUNA", &m) == NULL) {
      CHECK(m.n_models <= 4 && m.weight >= 1 && m.weight <= 100);
      if (m.text_len) CHECK((uint64_t)m.text_off + m.text_len <= sizeof rec0 && m.text_off >= YPACK_TEXT_MIN_OFF);
    }
  }
}

int main(void) {
  test_yupd();
  test_ybus_basics();
  test_ybus_floor(0);
  test_ybus_floor(5);
  test_ybus_floor(20);
  test_ybus_holder_vanishes();
  test_ybus_inventory();
  test_ybus_robustness();
  test_ypack();
  printf("%d checks, %d failed\n", checks, fails);
  return fails ? 1 : 0;
}
