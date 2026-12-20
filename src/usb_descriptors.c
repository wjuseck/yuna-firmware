// USB descriptors: serial (CDC, /dev/tty.usbmodem* on the Mac) + drive mode (MSC: the microSD card as a disk).
#include "tusb.h"
#include "stm32h7xx_hal.h"
#include <stdio.h>

static const tusb_desc_device_t desc_device = {
  .bLength = sizeof(tusb_desc_device_t), .bDescriptorType = TUSB_DESC_DEVICE, .bcdUSB = 0x0200,
  .bDeviceClass = TUSB_CLASS_MISC, .bDeviceSubClass = MISC_SUBCLASS_COMMON, .bDeviceProtocol = MISC_PROTOCOL_IAD,
  .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
  .idVendor = 0xCAFE, .idProduct = 0x4D44,   // bench-only IDs (TinyUSB example VID); real IDs before shipping
  .bcdDevice = 0x0090, .iManufacturer = 1, .iProduct = 2, .iSerialNumber = 3, .bNumConfigurations = 1
};
const uint8_t* tud_descriptor_device_cb(void) { return (const uint8_t*)&desc_device; }

enum { ITF_CDC = 0, ITF_CDC_DATA, ITF_MSC, ITF_TOTAL };
#define CONFIG_LEN (TUD_CONFIG_DESC_LEN + TUD_CDC_DESC_LEN + TUD_MSC_DESC_LEN)
static const uint8_t desc_cfg[] = {
  TUD_CONFIG_DESCRIPTOR(1, ITF_TOTAL, 0, CONFIG_LEN, 0x00, 100),
  TUD_CDC_DESCRIPTOR(ITF_CDC, 4, 0x81, 8, 0x02, 0x82, 64),
  TUD_MSC_DESCRIPTOR(ITF_MSC, 5, 0x03, 0x83, 64),
};
const uint8_t* tud_descriptor_configuration_cb(uint8_t i) { (void)i; return desc_cfg; }

static const char* str[] = { NULL, "Living Music Machines", "Yuna", NULL, "Yuna serial", "Yuna card" };
static uint16_t _str[33];
const uint16_t* tud_descriptor_string_cb(uint8_t idx, uint16_t langid) {
  (void)langid; char ser[25]; const char* s; uint8_t n;
  if (idx == 0) { _str[1] = 0x0409; n = 1; }
  else {
    if (idx == 3) { snprintf(ser, sizeof ser, "%08lX%08lX%08lX", HAL_GetUIDw0(), HAL_GetUIDw1(), HAL_GetUIDw2()); s = ser; }
    else if (idx < sizeof str / sizeof str[0] && str[idx]) s = str[idx]; else return NULL;
    for (n = 0; s[n] && n < 32; n++) _str[1 + n] = s[n];
  }
  _str[0] = (uint16_t)((TUSB_DESC_STRING << 8) | (2 * n + 2));
  return _str;
}
