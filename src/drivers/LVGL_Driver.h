#pragma once

#include <lvgl.h>
#include "lv_conf.h"
#include <esp_heap_caps.h>
#include "Display_ST7701.h"
#include "Touch_CST820.h"

#define LCD_WIDTH     ESP_PANEL_LCD_WIDTH
#define LCD_HEIGHT    ESP_PANEL_LCD_HEIGHT

/*  Draw buffer size, as a fraction of the screen.
 *
 *  This is the single most contended resource on the board. Two buffers
 *  of DMA-capable INTERNAL RAM are allocated here, and WiFi + mbedTLS
 *  need ~50 KB of the same pool for a TLS handshake.
 *
 *  At /10 (2 x 46 KB) the TLS handshake fails: measured 47 KB free with
 *  a largest contiguous block of only 30 KB, and every HTTPS request
 *  returned -1 before sending a byte.
 *
 *  At /20 (2 x 23 KB) we hand 46 KB back. A full-screen redraw becomes
 *  20 chunks instead of 10, which costs very little at our 10 Hz blip
 *  refresh.
 *
 *  Do NOT move these to PSRAM: they are the DMA source for
 *  esp_lcd_panel_draw_bitmap.
 */
#define LVGL_BUF_LEN  (ESP_PANEL_LCD_WIDTH * ESP_PANEL_LCD_HEIGHT / 20)

#define EXAMPLE_LVGL_TICK_PERIOD_MS  1

// Uncomment to log every press/release EDGE (not every poll) to serial.
// Use this to verify the touch latch: holding a finger still for 2 s must
// produce exactly one PRESS and one RELEASE, not an alternating stream.
//#define TOUCH_DEBUG

// Uncomment to log how long each framebuffer flush takes. Used to tell a
// pointer swap (tens of us) from a full 450 KB copy (milliseconds).
// Measured 40-46 us on this board, i.e. draw_bitmap swaps the framebuffer
// pointer rather than copying - which is what direct mode should do.
//#define FLUSH_TIMING

void Lvgl_print(const char *buf);
void flushDisplay(lv_disp_drv_t *disp_drv, const lv_area_t *area, lv_color_t *color_p);
void Lvgl_Touchpad_Read(lv_indev_drv_t * indev_drv, lv_indev_data_t * data);
void example_increase_lvgl_tick(void *arg);

void Lvgl_Init(void);
void Lvgl_Loop(void);