// Yuna: the band bus protocol (CAN FD on the two side ports). Pure logic, no HAL: bus.c moves the frames,
// tests/host_tests.c runs several nodes against a simulated bus.
//
// One shared bus: every module on a chain hears every frame. Nothing here knows positions (modules can sit in
// any row), only who is present.
//
// Frame = 29-bit extended id + up to 64 data bytes.
//   id   = priority(3) << 26 | type(8) << 18 | source short id(16)       (lower id wins arbitration)
//   data = [0] protocol major (1)  [1] minor  [2] type  [3] body length  [4..] body
// A receiver ignores frames with another major version, types it does not know, and bytes past the fields it knows,
// so later firmware can add messages and fields without breaking older modules.
//
// Messages:
//   HELLO   every 1 s: model, hardware family, flags, firmware version, UID, pack count + inventory hash, free card space
//   INV_REQ ask one node for its inventory (sent when its inventory hash changes)
//   INV     one pack per frame: id, version, size, flags
//   FLOOR   CLAIM / HELD / RELEASE: who is talking (so two modules never speak over each other)
//   EVENT   reserved for later firmware (tempo, fills, cues…); 1.0 ignores it
#pragma once
#include <stdint.h>
#include <stdbool.h>

#define YBUS_MAJOR 1
#define YBUS_MINOR 0
enum { YB_HELLO = 0x01, YB_INV_REQ = 0x02, YB_INV = 0x03, YB_FLOOR = 0x10, YB_EVENT = 0x20 };
enum { YB_FLOOR_CLAIM = 1, YB_FLOOR_HELD = 2, YB_FLOOR_RELEASE = 3 };

#define YBUS_MAX_PEERS   8
#define YBUS_MAX_INV     16
#define YBUS_TXQ         24
#define YBUS_HELLO_MS    1000u
#define YBUS_PEER_TTL_MS 3500u     // a peer not heard for this long has left
#define YBUS_HELD_MS     200u      // the floor holder repeats HELD this often
#define YBUS_FLOOR_TTL   650u      // a holder not heard for this long has let go (lost RELEASE, unplugged)
#define YBUS_CLAIM_MS    100u      // a claim stands if nobody better claims within this window
#define YBUS_BACKOFF_MS  1500u     // after releasing, wait this long before claiming again (others get a turn)

// flags in HELLO
#define YBF_SPEAKING 0x01
#define YBF_PERF     0x02
#define YBF_ASLEEP   0x04
#define YBF_SHH      0x08

typedef struct { uint32_t id; uint8_t len; uint8_t data[64]; } ybus_frame_t;
typedef struct { char id[13]; uint32_t version, size_mb; uint8_t flags; } ybus_pack_t;

typedef struct {
  uint8_t  uid[12];
  uint16_t sid;
  char     model[9];
  uint8_t  hw, flags;
  uint32_t fw, inv_hash, free_mb;
  uint8_t  n_packs;
  uint32_t last_seen;
  ybus_pack_t inv[YBUS_MAX_INV];
  uint8_t  inv_n;              // entries received so far
  uint32_t inv_have_hash;      // the hash the stored inventory belongs to (0 = none yet)
  uint32_t inv_req_t;
  bool     used;
} ybus_peer_t;

typedef enum { YFL_IDLE = 0, YFL_CLAIMING, YFL_MINE, YFL_WAITING } ybus_floor_t;

typedef struct {
  // self
  uint8_t  uid[12];
  char     model[9];
  uint8_t  hw, flags;
  uint32_t fw, free_mb;
  uint16_t sid; uint8_t salt;
  ybus_pack_t inv[YBUS_MAX_INV]; uint8_t inv_n; uint32_t inv_hash;
  // roster
  ybus_peer_t peer[YBUS_MAX_PEERS];
  uint32_t joins, leaves, sid_rehash, bad_frames;
  // floor
  ybus_floor_t fl;
  uint32_t fl_claim_t, fl_held_t, fl_release_t;
  uint16_t fl_other; uint32_t fl_other_t;   // who else holds or claims it, and when we last heard (0 = nobody)
  uint8_t  fl_session;
  bool     fl_lost;                         // we were MINE and gave it up to a conflicting holder
  // timers + tx queue
  uint32_t hello_t; bool started;
  ybus_frame_t txq[YBUS_TXQ]; uint8_t tx_head, tx_n; uint32_t tx_dropped;
} ybus_t;

void ybus_init(ybus_t* b, const char* model, uint8_t hw, uint32_t fw, const uint8_t uid[12]);
void ybus_set_status(ybus_t* b, uint8_t flags, uint32_t free_mb);
void ybus_set_inventory(ybus_t* b, const ybus_pack_t* packs, int n);
void ybus_rx(ybus_t* b, const ybus_frame_t* f, uint32_t now);
void ybus_tick(ybus_t* b, uint32_t now);                      // timers: HELLO, HELD, roster expiry, inventory requests
bool ybus_tx_pop(ybus_t* b, ybus_frame_t* out);                // next frame to send

// Floor. request() returns YFL_MINE when this module may speak now (at once if it is alone on the bus).
ybus_floor_t ybus_floor_request(ybus_t* b, uint32_t now);
void ybus_floor_release(ybus_t* b, uint32_t now);
bool ybus_floor_lost(ybus_t* b);                               // true once after a conflict took the floor away

// Roster
int  ybus_peer_count(const ybus_t* b);
const ybus_peer_t* ybus_peer_at(const ybus_t* b, int i);      // i-th present peer (0..count-1)
bool ybus_model_present(const ybus_t* b, const char* model);  // exact model name, e.g. "SNARIEL"
// Packs a peer has (complete inventory) that we lack or hold an older version of. Returns how many (<= max).
int  ybus_missing(const ybus_t* b, ybus_pack_t* out, int max);

// helpers (exposed for tests)
uint32_t ybus_inv_hash(const ybus_pack_t* p, int n);
uint8_t  ybus_dlc_len(uint8_t n);                              // round up to a CAN FD length (0-8,12,16,20,24,32,48,64)
uint16_t ybus_sid_from_uid(const uint8_t uid[12], uint8_t salt);
