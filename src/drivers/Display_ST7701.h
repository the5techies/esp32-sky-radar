#pragma once
#include <inttypes.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/spi_master.h"
#include "driver/gpio.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_rgb.h"

#include "driver/spi_master.h"
#include "driver/gpio.h"
#include "freertos/task.h"

#include "TCA9554PWR.h"
#include "LVGL_Driver.h"
#include "Touch_CST820.h"

#define LCD_CLK_PIN         2
#define LCD_MOSI_PIN        1
#define LCD_CS_PIN          ((gpio_num_t)42)  // GPIO for CS control (adjust for your board)
#define LCD_Backlight_PIN   6

// Backlight   
#define PWM_Channel     1       // PWM Channel   
#define Frequency       20000   // PWM frequency         
#define Resolution      10      // PWM resolution ratio MAX:13
#define Dutyfactor      500     // PWM Dutyfactor      
#define Backlight_MAX   100      

#define ESP_PANEL_LCD_WIDTH                       (480)
#define ESP_PANEL_LCD_HEIGHT                      (480)
#define ESP_PANEL_LCD_COLOR_BITS                  (16)
#define ESP_PANEL_LCD_RGB_PIXEL_BITS              (16)    // 24 | 16
#define ESP_PANEL_LCD_RGB_DATA_WIDTH              (16)
/*  Pixel clock.
 *
 *  Lowered from the vendor's 16 MHz because HSYNC/VSYNC artefacts persisted
 *  after PSRAM bandwidth was ruled out as the cause. Slowing the clock helps
 *  sync stability two ways at once:
 *
 *      16 MHz -> 58.5 Hz refresh, 32 MB/s scanout, ~34 us per line
 *      12 MHz -> 43.9 Hz refresh, 24 MB/s scanout, ~46 us per line
 *
 *  Less bus demand, AND a third more time per line for the bounce buffer to
 *  refill - so the existing 10 lines now cover ~457 us instead of ~342 us,
 *  without spending a byte of the scarce internal RAM.
 *
 *  43.9 Hz is invisible on a radar display. Raise back toward 16 MHz only if
 *  the artefacts stay gone.
 */
#define ESP_PANEL_LCD_RGB_TIMING_FREQ_HZ          (12 * 1000 * 1000)
#define ESP_PANEL_LCD_RGB_TIMING_HPW              (8)
#define ESP_PANEL_LCD_RGB_TIMING_HBP              (10)
#define ESP_PANEL_LCD_RGB_TIMING_HFP              (50)
#define ESP_PANEL_LCD_RGB_TIMING_VPW              (3)
#define ESP_PANEL_LCD_RGB_TIMING_VBP              (8)
#define ESP_PANEL_LCD_RGB_TIMING_VFP              (8)
/*  TWO framebuffers, used in LVGL "direct mode".
 *
 *  This value is coupled to disp_drv.full_refresh in LVGL_Driver.cpp -
 *  changing one without the other produces visible artefacts:
 *
 *    2 fb + full_refresh=0  -> each swap shows a buffer whose non-dirty
 *                              regions are one generation stale; the panel
 *                              alternates between two images (flicker).
 *    1 fb + full_refresh=0  -> LVGL writes the dirty region WHILE the panel
 *                              scans it out (tearing).
 *    2 fb + full_refresh=1  -> LVGL composes a whole frame into the back
 *                              buffer, then swaps. Correct.  <-- we use this
 *
 *  In direct mode LVGL's draw buffers ARE these framebuffers (fetched with
 *  esp_lcd_rgb_panel_get_frame_buffer), so they cost PSRAM but no internal
 *  RAM at all - which also returns the 2 x 23 KB of DMA-capable internal
 *  RAM the old partial-render draw buffers were holding.
 */
#define ESP_PANEL_LCD_RGB_FRAME_BUF_NUM           (2)     // 1/2/3
/*  Bounce buffer depth, in SCANLINES.
 *
 *  KEEP AT 10. This is the vendor default and it is the only value tested
 *  good on this panel.
 *
 *  Raising it to 20 (on the theory that a deeper buffer tolerates PSRAM
 *  contention for longer) made things measurably WORSE: the whole image
 *  shifted vertically, i.e. the panel lost frame sync rather than just
 *  glitching. Fewer, larger refills evidently miss their deadline harder
 *  than many small ones on this controller.
 */
#define ESP_PANEL_LCD_RGB_BOUNCE_BUF_LINES        (10)
                                                          // The size of the Bounce Buffer must satisfy `width_of_lcd * height_of_lcd = size_of_buffer * N`,
                                                          // where N is an even number.


////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
//////////////////// Please update the following configuration according to your board spec ////////////////////////////
////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

#define ESP_PANEL_LCD_PIN_NUM_RGB_HSYNC           (38)
#define ESP_PANEL_LCD_PIN_NUM_RGB_VSYNC           (39)
#define ESP_PANEL_LCD_PIN_NUM_RGB_DE              (40)
#define ESP_PANEL_LCD_PIN_NUM_RGB_PCLK            (41)
#define ESP_PANEL_LCD_PIN_NUM_RGB_DATA0           (5)
#define ESP_PANEL_LCD_PIN_NUM_RGB_DATA1           (45)
#define ESP_PANEL_LCD_PIN_NUM_RGB_DATA2           (48)
#define ESP_PANEL_LCD_PIN_NUM_RGB_DATA3           (47)
#define ESP_PANEL_LCD_PIN_NUM_RGB_DATA4           (21)
#define ESP_PANEL_LCD_PIN_NUM_RGB_DATA5           (14)
#define ESP_PANEL_LCD_PIN_NUM_RGB_DATA6           (13)
#define ESP_PANEL_LCD_PIN_NUM_RGB_DATA7           (12)
#define ESP_PANEL_LCD_PIN_NUM_RGB_DATA8           (11)
#define ESP_PANEL_LCD_PIN_NUM_RGB_DATA9           (10)
#define ESP_PANEL_LCD_PIN_NUM_RGB_DATA10          (9)
#define ESP_PANEL_LCD_PIN_NUM_RGB_DATA11          (46)
#define ESP_PANEL_LCD_PIN_NUM_RGB_DATA12          (3)
#define ESP_PANEL_LCD_PIN_NUM_RGB_DATA13          (8)
#define ESP_PANEL_LCD_PIN_NUM_RGB_DATA14          (18)
#define ESP_PANEL_LCD_PIN_NUM_RGB_DATA15          (17)
#define ESP_PANEL_LCD_PIN_NUM_RGB_DISP            (-1)

#define ESP_PANEL_LCD_BK_LIGHT_ON_LEVEL           (1)
#define ESP_PANEL_LCD_BK_LIGHT_OFF_LEVEL !ESP_PANEL_LCD_BK_LIGHT_ON_LEVEL

#define EXAMPLE_ENABLE_PRINT_LCD_FPS            (0)

extern uint8_t LCD_Backlight;
extern esp_lcd_panel_handle_t panel_handle;

/*  Recover a desynchronised RGB panel.
 *
 *  If PSRAM bandwidth is starved for longer than the bounce buffer can
 *  cover (10 lines ~= 300 us at a 16 MHz pixel clock), the RGB FIFO
 *  underruns and the panel loses sync PERMANENTLY - the image stays
 *  skewed or torn until the peripheral is restarted. Prevention is the
 *  real fix (keep large bursts off the PSRAM bus), but this is the
 *  escape hatch so a desync never requires a power cycle.
 *
 *  Returns true on success. Safe to call from the LVGL thread.         */
bool LCD_RestartPanel(void);

void ST7701_Init();

void LCD_Init();
void LCD_addWindow(uint16_t Xstart, uint16_t Xend, uint16_t Ystart, uint16_t Yend, uint8_t* color);

// backlight
void Backlight_Init();
void Set_Backlight(uint8_t Light);