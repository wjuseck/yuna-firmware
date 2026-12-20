// Yuna: band bus protocol (see ybus.h). No HAL.
#include "ybus.h"
#include <string.h>

#define PRIO_FLOOR 1u
#define PRIO_HELLO 4u
#define PRIO_INV   5u

static uint16_t rd16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t rd32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }
static void wr16(uint8_t* p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void wr32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }

uint8_t ybus_dlc_len(uint8_t n) {
  static const uint8_t L[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 12, 16, 20, 24, 32, 48, 64};
  for (unsigned i = 0; i < sizeof L; i++) if (L[i] >= n) return L[i];
  return 64;
}

static uint32_t crc32_upd(uint32_t c, const uint8_t* p, uint32_t n) {
  c = ~c;
  while (n--) { c ^= *p++; for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u))); }
  return ~c;
}

uint16_t ybus_sid_from_uid(const uint8_t uid[12], uint8_t salt) {
  uint32_t c = crc32_upd(0, uid, 12); c = crc32_upd(c, &salt, 1);
  uint16_t s = (uint16_t)(c ^ (c >> 16));
  if (s == 0 || s == 0xFFFF) s = 0x1234;                         // keep 0 free as "nobody"
  return s;
}

uint32_t ybus_inv_hash(const ybus_pack_t* p, int n) {
  uint32_t c = 0x59494E56u;                                      // 'YINV'
  for (int i = 0; i < n; i++) {
    uint8_t b[12 + 4 + 4 + 1];
    memset(b, 0, sizeof b);
    memcpy(b, p[i].id, strnlen(p[i].id, 12));
    wr32(b + 12, p[i].version); wr32(b + 16, p[i].size_mb); b[20] = p[i].flags;
    c = crc32_upd(c, b, sizeof b);
  }
  return n ? c : 0;                                              // 0 = "no packs" (and never confused with one)
}

// ── tx queue ──
static ybus_frame_t* tx_new(ybus_t* b, uint8_t prio, uint8_t type, uint8_t body_len) {
  if (b->tx_n >= YBUS_TXQ) { b->tx_dropped++; return 0; }
  ybus_frame_t* f = &b->txq[(b->tx_head + b->tx_n) % YBUS_TXQ];
  b->tx_n++;
  memset(f, 0, sizeof *f);
  f->id = ((uint32_t)prio << 26) | ((uint32_t)type << 18) | b->sid;
  f->data[0] = YBUS_MAJOR; f->data[1] = YBUS_MINOR; f->data[2] = type; f->data[3] = body_len;
  f->len = ybus_dlc_len((uint8_t)(4 + body_len));
  return f;
}
bool ybus_tx_pop(ybus_t* b, ybus_frame_t* out) {
  if (!b->tx_n) return false;
  *out = b->txq[b->tx_head];
  b->tx_head = (uint8_t)((b->tx_head + 1) % YBUS_TXQ); b->tx_n--;
  return true;
}

static void send_hello(ybus_t* b) {
  ybus_frame_t* f = tx_new(b, PRIO_HELLO, YB_HELLO, 38);
  if (!f) return;
  uint8_t* d = f->data + 4;
  memcpy(d, b->model, 8); d[8] = b->hw; d[9] = b->flags; wr32(d + 10, b->fw);
  memcpy(d + 14, b->uid, 12); d[26] = b->inv_n; d[27] = 0; wr32(d + 28, b->inv_hash); wr32(d + 32, b->free_mb);
  wr16(d + 36, b->sid);
}
static void send_floor(ybus_t* b, uint8_t op) {
  ybus_frame_t* f = tx_new(b, PRIO_FLOOR, YB_FLOOR, 4);
  if (!f) return;
  f->data[4] = op; f->data[5] = b->fl_session; wr16(f->data + 6, 0);
}
static void send_inv_req(ybus_t* b, uint16_t target) {
  ybus_frame_t* f = tx_new(b, PRIO_INV, YB_INV_REQ, 2);
  if (f) wr16(f->data + 4, target);
}
static void send_inv(ybus_t* b) {
  for (int i = 0; i < b->inv_n; i++) {
    ybus_frame_t* f = tx_new(b, PRIO_INV, YB_INV, 27);
    if (!f) return;
    uint8_t* d = f->data + 4;
    d[0] = (uint8_t)i; d[1] = b->inv_n; memcpy(d + 2, b->inv[i].id, 12);
    wr32(d + 14, b->inv[i].version); wr32(d + 18, b->inv[i].size_mb); d[22] = b->inv[i].flags;
    wr32(d + 23, b->inv_hash);
  }
}

void ybus_init(ybus_t* b, const char* model, uint8_t hw, uint32_t fw, const uint8_t uid[12]) {
  memset(b, 0, sizeof *b);
  strncpy(b->model, model, 8);
  b->hw = hw; b->fw = fw; memcpy(b->uid, uid, 12);
  b->sid = ybus_sid_from_uid(uid, 0);
}
void ybus_set_status(ybus_t* b, uint8_t flags, uint32_t free_mb) { b->flags = flags; b->free_mb = free_mb; }
void ybus_set_inventory(ybus_t* b, const ybus_pack_t* p, int n) {
  if (n < 0) n = 0;
  if (n > YBUS_MAX_INV) n = YBUS_MAX_INV;
  memcpy(b->inv, p, (size_t)n * sizeof *p); b->inv_n = (uint8_t)n;
  for (int i = 0; i < n; i++) b->inv[i].id[12] = 0;
  b->inv_hash = ybus_inv_hash(b->inv, n);
}

static ybus_peer_t* peer_by_uid(ybus_t* b, const uint8_t* uid) {
  for (int i = 0; i < YBUS_MAX_PEERS; i++) if (b->peer[i].used && !memcmp(b->peer[i].uid, uid, 12)) return &b->peer[i];
  return 0;
}
static ybus_peer_t* peer_by_sid(ybus_t* b, uint16_t sid) {
  for (int i = 0; i < YBUS_MAX_PEERS; i++) if (b->peer[i].used && b->peer[i].sid == sid) return &b->peer[i];
  return 0;
}

static void floor_heard(ybus_t* b, uint16_t sid, uint8_t op, uint32_t now) {
  if (op == YB_FLOOR_RELEASE) {
    if (b->fl_other == sid) { b->fl_other = 0; b->fl_other_t = 0; if (b->fl == YFL_WAITING) b->fl = YFL_IDLE; }
    return;
  }
  if (op != YB_FLOOR_CLAIM && op != YB_FLOOR_HELD) return;
  switch (b->fl) {
    case YFL_CLAIMING:
      // A holder always wins over a claim; between two claims the lower short id wins.
      if (op == YB_FLOOR_HELD || sid < b->sid) { b->fl = YFL_WAITING; b->fl_other = sid; b->fl_other_t = now; }
      break;
    case YFL_MINE:
      if (sid < b->sid && op == YB_FLOOR_HELD) {     // two holders (a lost frame): the lower id keeps it
        b->fl = YFL_WAITING; b->fl_lost = true; b->fl_other = sid; b->fl_other_t = now; b->fl_release_t = now;
      } else send_floor(b, YB_FLOOR_HELD);           // remind the other one that it is taken
      break;
    default:
      if (!b->fl_other || b->fl_other == sid || sid < b->fl_other || now - b->fl_other_t > YBUS_FLOOR_TTL) {
        b->fl_other = sid; b->fl_other_t = now;
      }
      if (b->fl == YFL_IDLE) b->fl = YFL_WAITING;
      break;
  }
}

void ybus_rx(ybus_t* b, const ybus_frame_t* f, uint32_t now) {
  if (f->len < 4 || f->len > 64) { b->bad_frames++; return; }
  const uint8_t* d = f->data;
  if (d[0] != YBUS_MAJOR) return;                                  // a future major version: not for us
  const uint8_t type = d[2], blen = d[3];
  if (((f->id >> 18) & 0xFF) != type || 4u + blen > f->len) { b->bad_frames++; return; }
  const uint16_t sid = (uint16_t)(f->id & 0xFFFF);
  const uint8_t* p = d + 4;
  switch (type) {
    case YB_HELLO: {
      if (blen < 38) { b->bad_frames++; return; }
      const uint8_t* uid = p + 14;
      if (!memcmp(uid, b->uid, 12)) return;                         // our own frame (cannot happen on CAN, but cheap)
      if (sid == b->sid) {                                           // two modules derived the same short id:
        if (memcmp(b->uid, uid, 12) > 0) {                           // the larger UID picks a new one
          b->salt++; b->sid = ybus_sid_from_uid(b->uid, b->salt); b->sid_rehash++;
        }
      }
      ybus_peer_t* pe = peer_by_uid(b, uid);
      if (!pe) {
        for (int i = 0; i < YBUS_MAX_PEERS && !pe; i++) if (!b->peer[i].used) pe = &b->peer[i];
        if (!pe) return;                                             // roster full: ignore the ninth module
        memset(pe, 0, sizeof *pe); pe->used = true; memcpy(pe->uid, uid, 12); b->joins++;
      }
      memcpy(pe->model, p, 8); pe->model[8] = 0;
      pe->hw = p[8]; pe->flags = p[9]; pe->fw = rd32(p + 10);
      pe->n_packs = p[26]; pe->inv_hash = rd32(p + 28); pe->free_mb = rd32(p + 32);
      pe->sid = sid; pe->last_seen = now;
      if (pe->inv_hash != pe->inv_have_hash && pe->n_packs == 0) { pe->inv_n = 0; pe->inv_have_hash = pe->inv_hash; }
      break;
    }
    case YB_INV_REQ:
      if (blen >= 2 && rd16(p) == b->sid) send_inv(b);
      break;
    case YB_INV: {
      if (blen < 27) { b->bad_frames++; return; }
      ybus_peer_t* pe = peer_by_sid(b, sid);
      if (!pe) return;
      const uint8_t idx = p[0], tot = p[1]; const uint32_t h = rd32(p + 23);
      if (h != pe->inv_hash || tot > YBUS_MAX_INV || idx >= tot) return;   // stale or out of range
      if (idx == 0) pe->inv_n = 0;
      if (idx != pe->inv_n) return;                                   // out of order: wait for the next request
      ybus_pack_t* k = &pe->inv[pe->inv_n++];
      memcpy(k->id, p + 2, 12); k->id[12] = 0;
      k->version = rd32(p + 14); k->size_mb = rd32(p + 18); k->flags = p[22];
      if (pe->inv_n == tot) pe->inv_have_hash = h;
      break;
    }
    case YB_FLOOR:
      if (blen >= 2) floor_heard(b, sid, p[0], now);
      break;
    default:
      break;                                                          // EVENT and anything newer: ignored by 1.0
  }
}

void ybus_tick(ybus_t* b, uint32_t now) {
  if (!b->started || now - b->hello_t >= YBUS_HELLO_MS) { b->started = true; b->hello_t = now; send_hello(b); }
  for (int i = 0; i < YBUS_MAX_PEERS; i++) {
    ybus_peer_t* pe = &b->peer[i];
    if (!pe->used) continue;
    if (now - pe->last_seen > YBUS_PEER_TTL_MS) {
      if (b->fl_other == pe->sid) { b->fl_other = 0; b->fl_other_t = 0; }
      pe->used = false; b->leaves++; continue;
    }
    if (pe->n_packs && pe->inv_hash != pe->inv_have_hash && now - pe->inv_req_t >= 2000u) {
      pe->inv_req_t = now; pe->inv_n = 0; send_inv_req(b, pe->sid);
    }
  }
  if (b->fl_other && now - b->fl_other_t > YBUS_FLOOR_TTL) {
    b->fl_other = 0; b->fl_other_t = 0;
    if (b->fl == YFL_WAITING) b->fl = YFL_IDLE;
  }
  if (b->fl == YFL_MINE && now - b->fl_held_t >= YBUS_HELD_MS) { b->fl_held_t = now; send_floor(b, YB_FLOOR_HELD); }
}

ybus_floor_t ybus_floor_request(ybus_t* b, uint32_t now) {
  if (b->fl == YFL_MINE) return YFL_MINE;
  if (ybus_peer_count(b) == 0) {                                     // alone: never wait
    b->fl = YFL_MINE; b->fl_session++; b->fl_held_t = now; b->fl_other = 0;
    return YFL_MINE;
  }
  if (b->fl_other && now - b->fl_other_t <= YBUS_FLOOR_TTL) { b->fl = YFL_WAITING; return YFL_WAITING; }
  if (b->fl == YFL_CLAIMING) {
    if (now - b->fl_claim_t >= YBUS_CLAIM_MS) {
      b->fl = YFL_MINE; b->fl_held_t = now; send_floor(b, YB_FLOOR_HELD);
      return YFL_MINE;
    }
    return YFL_CLAIMING;
  }
  if (b->fl_release_t && now - b->fl_release_t < YBUS_BACKOFF_MS) return YFL_WAITING;
  b->fl = YFL_CLAIMING; b->fl_claim_t = now; b->fl_session++;
  send_floor(b, YB_FLOOR_CLAIM);
  return YFL_CLAIMING;
}

void ybus_floor_release(ybus_t* b, uint32_t now) {
  if (b->fl == YFL_MINE || b->fl == YFL_CLAIMING) {
    if (ybus_peer_count(b) > 0) send_floor(b, YB_FLOOR_RELEASE);
    b->fl_release_t = now | 1u;
  }
  b->fl = b->fl_other ? YFL_WAITING : YFL_IDLE;
}

bool ybus_floor_lost(ybus_t* b) { const bool l = b->fl_lost; b->fl_lost = false; return l; }

int ybus_peer_count(const ybus_t* b) {
  int n = 0; for (int i = 0; i < YBUS_MAX_PEERS; i++) if (b->peer[i].used) n++;
  return n;
}
const ybus_peer_t* ybus_peer_at(const ybus_t* b, int k) {
  for (int i = 0; i < YBUS_MAX_PEERS; i++) if (b->peer[i].used && k-- == 0) return &b->peer[i];
  return 0;
}
bool ybus_model_present(const ybus_t* b, const char* model) {
  for (int i = 0; i < YBUS_MAX_PEERS; i++) if (b->peer[i].used && !strncmp(b->peer[i].model, model, 8)) return true;
  return false;
}

int ybus_missing(const ybus_t* b, ybus_pack_t* out, int max) {
  int n = 0;
  for (int i = 0; i < YBUS_MAX_PEERS; i++) {
    const ybus_peer_t* pe = &b->peer[i];
    if (!pe->used || !pe->inv_have_hash || pe->inv_have_hash != pe->inv_hash) continue;   // only complete inventories
    for (int k = 0; k < pe->inv_n; k++) {
      const ybus_pack_t* q = &pe->inv[k];
      bool have = false;
      for (int j = 0; j < b->inv_n; j++) if (!strncmp(b->inv[j].id, q->id, 12) && b->inv[j].version >= q->version) { have = true; break; }
      for (int j = 0; j < n && !have; j++) if (!strncmp(out[j].id, q->id, 12) && out[j].version >= q->version) have = true;
      if (have) continue;
      int slot = -1;                                               // an older version already listed: replace it
      for (int j = 0; j < n; j++) if (!strncmp(out[j].id, q->id, 12)) slot = j;
      if (slot < 0) { if (n >= max) continue; slot = n++; }
      out[slot] = *q;
    }
  }
  return n;
}
