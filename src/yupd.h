// Yuna: firmware update file (YUNA.UPD) and the trial/rollback decision. Pure logic, no HAL:
// tests/host_tests.c compiles it on a PC.
//
// YUNA.UPD = a 512-byte header + the firmware image (the same bytes DFU would flash at 0x08000000).
// Header, little-endian:
//     0  u32  magic 'YUP1'
//     4  u16  header version (1; anything else is refused)
//     6  u16  header length (512)
//     8  char product[8]     "YUNA" + zero padding (a Snariel image can never install on Yuna)
//    16  u16  hardware family (4 = the one-chip STM32H743 board, rev 4.x)
//    18  u16  reserved (0)
//    20  u32  firmware version (major*1000 + minor*100 + patch, e.g. 900 = 0.9.0)
//    24  u32  image size in bytes
//    28  u32  load address (0x08000000)
//    32  u32  key id (the first 4 bytes of the public key, little-endian)
//    36  u32  flags (0)
//    40  u8   image SHA-512[64]
//   104..447  zero
//   448  u8   Ed25519 signature[64] over bytes 0..447
//   512  image
#pragma once
#include <stdint.h>
#include <stdbool.h>

#define YUPD_MAGIC        0x31505559u          // 'YUP1'
#define YUPD_HDR_LEN      512u
#define YUPD_SIGNED_LEN   448u
#define YUPD_HW_FAMILY    4u
#define YUPD_LOAD_ADDR    0x08000000u
#define YUPD_MAX_IMAGE    (7u * 128u * 1024u)   // sectors 0-6 of one bank; sector 7 holds the settings log

typedef struct {
  uint16_t hdr_ver, hdr_len, hw_family;
  char     product[9];
  uint32_t fw_version, image_size, load_addr, key_id, flags;
  uint8_t  image_sha512[64];
  uint8_t  sig[64];
} yupd_hdr_t;

typedef enum {
  YUPD_OK = 0,
  YUPD_E_SHORT,        // fewer than 512 bytes
  YUPD_E_MAGIC,        // not an update file
  YUPD_E_HDRVER,       // made for a newer installer
  YUPD_E_PRODUCT,      // another module's firmware
  YUPD_E_HW,           // another board family
  YUPD_E_SIZE,         // empty or too big for a bank
  YUPD_E_ADDR,         // wrong load address
  YUPD_E_KEY,          // signed with a different key
  YUPD_E_SIG,          // signature does not verify
  YUPD_E_HASH,         // image bytes do not match the signed hash
  YUPD_E_VECTORS,      // the image does not look like firmware (stack/reset vector)
  YUPD_E_OLD,          // not newer than what is running
  YUPD_E_FAILED_BEFORE // this version already failed its trial and was rolled back
} yupd_err_t;

const char* yupd_err_str(yupd_err_t e);

// Parse + check everything that can be checked from the header alone: magic, versions, product, family, size,
// address, key id and the Ed25519 signature (with pubkey). Does not touch the image.
yupd_err_t yupd_parse(const uint8_t* buf, uint32_t len, const uint8_t pubkey[32], yupd_hdr_t* out);

// After hashing the image: compare with the signed hash and sanity-check the vector table
// (initial SP inside RAM, reset handler inside the image, Thumb bit set).
yupd_err_t yupd_check_image(const yupd_hdr_t* h, const uint8_t computed_sha512[64], const uint8_t first8[8]);

// Should this (valid) file be installed on a module running `running` that remembers `failed_ver`?
yupd_err_t yupd_should_install(const yupd_hdr_t* h, uint32_t running, uint32_t failed_ver);

// "0.9.0" style; buf >= 16
void yupd_ver_str(uint32_t v, char* buf);

// ── Trial / rollback ──
// The update state lives in the settings log (spare words of each record): pending version, boot tries,
// failed version, install attempts. On every boot, before anything else:
typedef struct { uint32_t pending, tries, failed, attempts; } yupd_state_t;
typedef enum {
  YBOOT_NORMAL = 0,    // nothing pending
  YBOOT_TRIAL,         // we are the new image, still on trial: save the new tries count, confirm after a healthy run
  YBOOT_ROLLBACK,      // we are the new image and it has failed too many boots: save state, swap back, reset
  YBOOT_NOT_SWAPPED    // something was pending but we are not it (the swap never happened): clear it
} yupd_boot_t;
#define YUPD_MAX_TRIES     3u   // boots without a confirm before rolling back
#define YUPD_MAX_ATTEMPTS  2u   // installs of the same version that never booted before giving up on it
// Decides what to do and writes the state to save into *next (always save it when it differs from *cur).
yupd_boot_t yupd_boot_decide(const yupd_state_t* cur, uint32_t running, yupd_state_t* next);
// The new image ran healthily: the state to save.
void yupd_confirm(const yupd_state_t* cur, yupd_state_t* next);
// Just before swapping to a freshly written image of version v: the state to save.
void yupd_arm(const yupd_state_t* cur, uint32_t v, yupd_state_t* next);
