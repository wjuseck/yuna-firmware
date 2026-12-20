// Waveshare 1.54" ST7789 (240x240) on SPI1 — polled transfers, full-frame redraw.
// Lessons from the first prototype: CS must toggle per command and per
// frame; INVON; MADCTL 0x00; SCK/MOSI at very-high speed; SPI kernel >= 48 MHz (PLL1Q = 100 MHz, /4 = 25 MHz).
#include "lcd.h"
#include "board.h"
#include <string.h>
#include <stdarg.h>
#include <stdio.h>

extern const uint8_t font8x16[95][16];
extern void usb_poll(void);   // keep USB serviced during long transfers

static SPI_HandleTypeDef hspi;
static uint16_t fb[LCD_W * LCD_H];   // AXI SRAM (.bss), D-cache is off in this build
bool g_lcd_ok = false;

static inline void cs(int v)  { HAL_GPIO_WritePin(LCD_CS_PORT, LCD_CS_PIN, v ? GPIO_PIN_SET : GPIO_PIN_RESET); }
static inline void dc(int v)  { HAL_GPIO_WritePin(LCD_DC_PORT, LCD_DC_PIN, v ? GPIO_PIN_SET : GPIO_PIN_RESET); }

static void cmd(uint8_t c) { cs(0); dc(0); HAL_SPI_Transmit(&hspi, &c, 1, 10); cs(1); }
static void data(const uint8_t* d, uint16_t n) { cs(0); dc(1); HAL_SPI_Transmit(&hspi, (uint8_t*)d, n, 50); cs(1); }
static void data1(uint8_t d) { data(&d, 1); }

// Orientation. The ST7789 has 240x320 of RAM; a 240x240 panel needs an 80-pixel offset in the two
// orientations that mirror Y (as Adafruit_ST7789). Board 1 (Oct 30): 0x00 showed the picture rotated
// 90 deg CCW on Yuna's panel mount, so the default is 1 (MX|MV = 90 deg CW). Serial key 'o' cycles all four.
static const uint8_t rot_madctl[4] = {0x00, 0x60, 0xC0, 0xA0};
static const uint8_t rot_xoff[4]   = {0, 0, 0, 80};
static const uint8_t rot_yoff[4]   = {0, 0, 80, 0};
static int rot = 1;
static uint32_t spi_presc = SPI_BAUDRATEPRESCALER_2;   // 50 MHz for 30 fps video (18.4 ms a frame); z key steps down

static void window(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1) {
  x0 += rot_xoff[rot]; x1 += rot_xoff[rot]; y0 += rot_yoff[rot]; y1 += rot_yoff[rot];
  uint8_t ca[4] = {x0 >> 8, x0 & 0xFF, x1 >> 8, x1 & 0xFF};
  uint8_t ra[4] = {y0 >> 8, y0 & 0xFF, y1 >> 8, y1 & 0xFF};
  cmd(0x2A); data(ca, 4);
  cmd(0x2B); data(ra, 4);
  cmd(0x2C);
}

void lcd_init(void) {
  GPIO_InitTypeDef g = {0};
  // control lines
  g.Mode = GPIO_MODE_OUTPUT_PP; g.Pull = GPIO_NOPULL; g.Speed = GPIO_SPEED_FREQ_HIGH;
  g.Pin = LCD_CS_PIN | LCD_DC_PIN | LCD_BL_PIN; HAL_GPIO_Init(GPIOB, &g);
  g.Pin = LCD_RST_PIN; HAL_GPIO_Init(LCD_RST_PORT, &g);
  cs(1); dc(1);
  HAL_GPIO_WritePin(LCD_BL_PORT, LCD_BL_PIN, GPIO_PIN_SET);
  // SPI1 SCK/MOSI
  g.Mode = GPIO_MODE_AF_PP; g.Speed = GPIO_SPEED_FREQ_VERY_HIGH; g.Alternate = GPIO_AF5_SPI1;
  g.Pin = LCD_SCK_PIN | LCD_MOSI_PIN; HAL_GPIO_Init(GPIOB, &g);

  __HAL_RCC_SPI1_CLK_ENABLE();
  hspi.Instance = SPI1;
  hspi.Init.Mode = SPI_MODE_MASTER;
  hspi.Init.Direction = SPI_DIRECTION_2LINES_TXONLY;
  hspi.Init.DataSize = SPI_DATASIZE_8BIT;
  hspi.Init.CLKPolarity = SPI_POLARITY_LOW;
  hspi.Init.CLKPhase = SPI_PHASE_1EDGE;
  hspi.Init.NSS = SPI_NSS_SOFT;
  hspi.Init.BaudRatePrescaler = spi_presc;
  hspi.Init.FirstBit = SPI_FIRSTBIT_MSB;
  hspi.Init.TIMode = SPI_TIMODE_DISABLE;
  hspi.Init.CRCCalculation = SPI_CRCCALCULATION_DISABLE;
  hspi.Init.NSSPMode = SPI_NSS_PULSE_DISABLE;
  hspi.Init.FifoThreshold = SPI_FIFO_THRESHOLD_01DATA;
  hspi.Init.MasterKeepIOState = SPI_MASTER_KEEP_IO_STATE_ENABLE;
  if (HAL_SPI_Init(&hspi) != HAL_OK) return;

  HAL_GPIO_WritePin(LCD_RST_PORT, LCD_RST_PIN, GPIO_PIN_SET);   HAL_Delay(10);
  HAL_GPIO_WritePin(LCD_RST_PORT, LCD_RST_PIN, GPIO_PIN_RESET); HAL_Delay(10);
  HAL_GPIO_WritePin(LCD_RST_PORT, LCD_RST_PIN, GPIO_PIN_SET);   HAL_Delay(120);

  cmd(0x01); HAL_Delay(150);       // SWRESET
  cmd(0x11); HAL_Delay(120);       // SLPOUT
  cmd(0x3A); data1(0x55);          // COLMOD RGB565
  cmd(0x36); data1(rot_madctl[rot]); // MADCTL (see rot above)
  cmd(0x21);                       // INVON (Waveshare 1.54" needs it)
  cmd(0x13); HAL_Delay(10);        // NORON
  cmd(0x29); HAL_Delay(10);        // DISPON
  g_lcd_ok = true;                 // write-only bus: "ok" means init ran, the eye is the real test
}

int lcd_rotate_next(void) {
  rot = (rot + 1) & 3;
  if (g_lcd_ok) { cmd(0x36); data1(rot_madctl[rot]); }
  return rot;
}

void lcd_flush(void) {
  if (!g_lcd_ok) return;
  window(0, 0, LCD_W - 1, LCD_H - 1);
  // ST7789 wants big-endian RGB565; swap into a small line buffer per chunk.
  static uint8_t line[LCD_W * 2 * 8];
  cs(0); dc(1);
  for (int y = 0; y < LCD_H; y += 8) {
    for (int i = 0; i < LCD_W * 8; i++) {
      uint16_t p = fb[y * LCD_W + i];
      line[2 * i] = p >> 8; line[2 * i + 1] = p & 0xFF;
    }
    HAL_SPI_Transmit(&hspi, line, sizeof line, 50);
    if ((y & 31) == 0) usb_poll();
  }
  cs(1);
}

void lcd_fill(uint16_t c) { for (int i = 0; i < LCD_W * LCD_H; i++) fb[i] = c; }

void lcd_rect(int x, int y, int w, int h, uint16_t c) {
  for (int j = y; j < y + h; j++) {
    if (j < 0 || j >= LCD_H) continue;
    for (int i = x; i < x + w; i++) if (i >= 0 && i < LCD_W) fb[j * LCD_W + i] = c;
  }
}

void lcd_text(int col, int row, uint16_t fg, uint16_t bg, const char* s) {
  int x0 = col * 8, y0 = row * 16;
  for (; *s && x0 <= LCD_W - 8; s++, x0 += 8) {
    unsigned ch = (unsigned char)*s; if (ch < 32 || ch > 126) ch = '?';
    const uint8_t* gph = font8x16[ch - 32];
    for (int y = 0; y < 16; y++) {
      if (y0 + y >= LCD_H) break;
      uint16_t* p = &fb[(y0 + y) * LCD_W + x0];
      for (int x = 0; x < 8; x++) p[x] = (gph[y] & (0x80 >> x)) ? fg : bg;
    }
  }
}

void lcd_printf(int col, int row, uint16_t fg, uint16_t bg, const char* fmt, ...) {
  char b[32]; va_list a; va_start(a, fmt); vsnprintf(b, sizeof b, fmt, a); va_end(a);
  // pad to the end of the line so old text is overwritten
  size_t n = strlen(b); while (n < 30 - (size_t)col && n < sizeof b - 1) b[n++] = ' '; b[n] = 0;
  lcd_text(col, row, fg, bg, b);
}

// ── whole-frame DMA (video). The frame is 240x240 RGB565 in wire byte order (big-endian), 115,200 B.
//    H7 SPI moves at most 65,535 items per transfer, so the frame goes as two halves; CS stays low across both.
static DMA_HandleTypeDef hdma_lcd;
static volatile int lcd_dma_stage = 0;           // 0 idle, 1 first half in flight, 2 second half in flight
static const uint8_t* lcd_dma_buf;
#define LCD_FRAME_BYTES (LCD_W * LCD_H * 2)
#define LCD_HALF (LCD_FRAME_BYTES / 2)

void lcd_set_speed(int s) { spi_presc = s == 0 ? SPI_BAUDRATEPRESCALER_2 : s == 1 ? SPI_BAUDRATEPRESCALER_4 : SPI_BAUDRATEPRESCALER_8; }

void lcd_dma_init(void) {
  __HAL_RCC_DMA1_CLK_ENABLE();
  hdma_lcd.Instance = DMA1_Stream1;
  hdma_lcd.Init.Request = DMA_REQUEST_SPI1_TX;
  hdma_lcd.Init.Direction = DMA_MEMORY_TO_PERIPH;
  hdma_lcd.Init.PeriphInc = DMA_PINC_DISABLE;
  hdma_lcd.Init.MemInc = DMA_MINC_ENABLE;
  hdma_lcd.Init.PeriphDataAlignment = DMA_PDATAALIGN_BYTE;
  hdma_lcd.Init.MemDataAlignment = DMA_MDATAALIGN_BYTE;
  hdma_lcd.Init.Mode = DMA_NORMAL;
  hdma_lcd.Init.Priority = DMA_PRIORITY_MEDIUM;
  hdma_lcd.Init.FIFOMode = DMA_FIFOMODE_DISABLE;
  HAL_DMA_Init(&hdma_lcd);
  __HAL_LINKDMA(&hspi, hdmatx, hdma_lcd);
  HAL_NVIC_SetPriority(DMA1_Stream1_IRQn, 4, 0); HAL_NVIC_EnableIRQ(DMA1_Stream1_IRQn);
  HAL_NVIC_SetPriority(SPI1_IRQn, 4, 0);         HAL_NVIC_EnableIRQ(SPI1_IRQn);
}
void DMA1_Stream1_IRQHandler(void) { HAL_DMA_IRQHandler(&hdma_lcd); }
void SPI1_IRQHandler(void) { HAL_SPI_IRQHandler(&hspi); }

void HAL_SPI_TxCpltCallback(SPI_HandleTypeDef* h) {
  if (h != &hspi) return;
  if (lcd_dma_stage == 1) {
    lcd_dma_stage = 2;
    if (HAL_SPI_Transmit_DMA(&hspi, (uint8_t*)lcd_dma_buf + LCD_HALF, LCD_HALF) != HAL_OK) { cs(1); lcd_dma_stage = 0; }
  } else { cs(1); lcd_dma_stage = 0; }
}
void HAL_SPI_ErrorCallback(SPI_HandleTypeDef* h) { if (h == &hspi) { cs(1); lcd_dma_stage = 0; } }

bool lcd_dma_busy(void) { return lcd_dma_stage != 0; }

// buf must stay untouched until lcd_dma_busy() is false, and must already be clean in memory (D-cache).
bool lcd_frame_dma(const uint8_t* buf) {
  if (!g_lcd_ok || lcd_dma_stage) return false;
  window(0, 0, LCD_W - 1, LCD_H - 1);
  lcd_dma_buf = buf;
  cs(0); dc(1);
  lcd_dma_stage = 1;
  if (HAL_SPI_Transmit_DMA(&hspi, (uint8_t*)buf, LCD_HALF) != HAL_OK) { cs(1); lcd_dma_stage = 0; return false; }
  return true;
}
