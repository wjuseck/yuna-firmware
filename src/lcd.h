#pragma once
#include <stdint.h>
#include <stdbool.h>

#define LCD_W 240
#define LCD_H 240

// RGB565
#define C_BLACK  0x0000
#define C_WHITE  0xFFFF
#define C_RED    0xF800
#define C_GREEN  0x07E0
#define C_BLUE   0x001F
#define C_YELLOW 0xFFE0
#define C_CYAN   0x07FF
#define C_GREY   0x8410
#define C_DKGREY 0x2104
#define C_PURPLE 0x780F

extern bool g_lcd_ok;
void lcd_init(void);
void lcd_fill(uint16_t c);
void lcd_rect(int x, int y, int w, int h, uint16_t c);
void lcd_text(int col, int row, uint16_t fg, uint16_t bg, const char* s);
void lcd_printf(int col, int row, uint16_t fg, uint16_t bg, const char* fmt, ...);
void lcd_flush(void);
int  lcd_rotate_next(void);   // cycles 0..3, returns the new orientation
void lcd_set_speed(int s);                 // 0 = 50 MHz (default), 1 = 25, 2 = 12.5; takes effect at the next lcd_init()
void lcd_dma_init(void);                   // after lcd_init()
bool lcd_frame_dma(const uint8_t* buf);    // start a full 240x240 frame (wire order, 115,200 B); false if busy
bool lcd_dma_busy(void);
