// Cross-check: files made by the Python tools must pass the C parsers the firmware uses (and tampered ones must not).
//   xcheck upd FILE.UPD [expect_ok|expect_fail]    (key from src/ykey.h, exactly what the firmware compiles in)
//   xcheck ypk FILE.YPK [expect_ok|expect_fail]
#include "yupd.h"
#include "ypack.h"
#include "ykey.h"
#include "monocypher-ed25519.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t* slurp(const char* p, long* n) {
  FILE* f = fopen(p, "rb"); if (!f) { perror(p); exit(2); }
  fseek(f, 0, SEEK_END); *n = ftell(f); fseek(f, 0, SEEK_SET);
  uint8_t* b = malloc((size_t)*n + 1); if (fread(b, 1, (size_t)*n, f) != (size_t)*n) exit(2); fclose(f); return b;
}

int main(int argc, char** argv) {
  if (argc < 4) return 2;
  const int want_ok = !strcmp(argv[3], "expect_ok");
  long n; uint8_t* b = slurp(argv[2], &n);
  int ok; const char* why = "";
  if (!strcmp(argv[1], "upd")) {
    yupd_hdr_t h;
    yupd_err_t e = yupd_parse(b, (uint32_t)n, YUNA_PUBKEY, &h);
    if (e == YUPD_OK && (uint64_t)n < YUPD_HDR_LEN + (uint64_t)h.image_size) e = YUPD_E_SHORT;
    if (e == YUPD_OK) { uint8_t hs[64]; crypto_sha512(hs, b + 512, h.image_size); e = yupd_check_image(&h, hs, b + 512); }
    ok = e == YUPD_OK; why = yupd_err_str(e);
    if (ok) { char v[16]; yupd_ver_str(h.fw_version, v); printf("%s: OK firmware %s, %lu bytes\n", argv[2], v, (unsigned long)h.image_size); }
  } else {
    ypack_manifest_t m;
    if (n < 115200) { ok = 0; why = "short"; }
    else { why = ypack_parse(b, 115200, "YUNA", &m); ok = !why; if (!why) why = ""; }
    if (ok) printf("%s: OK pack %s v%u cond %u models %u weight %u text %u@%u title \"%s\"\n", argv[2], m.id, m.version, m.cond, m.n_models, m.weight, m.text_len, m.text_off, m.title);
  }
  if (!ok) printf("%s: refused (%s)\n", argv[2], why);
  free(b);
  return ok == want_ok ? 0 : 1;
}
