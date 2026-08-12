/*****************************************************************************
  | File        :   LVGL_Driver.cpp
  
  | help        : 
    The provided LVGL library file must be installed first
    Optimized version with DMA-aligned buffers for better performance
******************************************************************************/
#include "LVGL_Driver.h"

static lv_disp_draw_buf_t disp_buf;

/*  DIRECT MODE: LVGL's draw buffers are the RGB driver's own PSRAM
 *  framebuffers, fetched in Lvgl_Init() with
 *  esp_lcd_rgb_panel_get_frame_buffer(). Nothing is allocated here.
 *
 *  The previous 2 x 23 KB of MALLOC_CAP_DMA internal RAM is no longer
 *  needed - which matters, because that is the same pool mbedTLS draws
 *  its ~30 KB contiguous handshake allocation from.
 */
static lv_color_t* fb0 = NULL;
static lv_color_t* fb1 = NULL;

/* Serial debugging */
void Lvgl_print(const char * buf)
{
    // Serial.printf(buf);
    // Serial.flush();
}

/* Display flushing
   Displays LVGL content on the LCD
   This function implements associating LVGL data to the LCD screen
*/
void flushDisplay(lv_disp_drv_t *disp_drv, const lv_area_t *area, lv_color_t *color_p)
{
    /*  Direct mode: `color_p` is one of the two panel framebuffers and LVGL
     *  has just finished composing a whole frame into it. Handing the full
     *  screen to draw_bitmap makes the driver switch to that buffer, so the
     *  swap is atomic from the panel's point of view.
     *
     *  The area argument is ignored deliberately: with full_refresh = 1 it
     *  is always the entire screen, and passing a sub-area here would make
     *  the driver treat a partial region as the new frame.
     */
#ifdef FLUSH_TIMING
    /*  Is draw_bitmap SWAPPING the framebuffer, or COPYING it?
     *
     *  The RGB driver ships precompiled, so this is measurable but not
     *  readable. A pointer swap is tens of microseconds. A 450 KB
     *  PSRAM-to-PSRAM copy is milliseconds, and would put ~900 KB of
     *  traffic per frame on the same bus the panel is scanning out of -
     *  which would be the whole flicker story.
     */
    uint32_t t0 = micros();
#endif

    LCD_addWindow(0, ESP_PANEL_LCD_WIDTH - 1, 0, ESP_PANEL_LCD_HEIGHT - 1,
                  (uint8_t *)color_p);

#ifdef FLUSH_TIMING
    uint32_t dt = micros() - t0;
    static uint32_t n = 0, sum = 0, worst = 0;
    n++; sum += dt; if (dt > worst) worst = dt;
    if (n >= 30) {
        printf("[flush] avg %lu us  worst %lu us  (%lu frames)  %s\r\n",
               (unsigned long)(sum / n), (unsigned long)worst, (unsigned long)n,
               (sum / n) > 2000 ? "<-- COPYING, not swapping" : "swap");
        n = sum = worst = 0;
    }
#endif

    lv_disp_flush_ready(disp_drv);
}

/* Read the touchpad */
void Lvgl_Touchpad_Read(lv_indev_drv_t * indev_drv, lv_indev_data_t * data)
{
    /*  LATCHED touch state.
     *
     *  LVGL needs a CONTINUOUS press to recognise a drag or swipe. This
     *  callback used to zero touch_data after every poll, so the reported
     *  state depended on a successful I2C read landing inside each ~30 ms
     *  indev period. A single missed read - routine, because core-0
     *  sensor_task shares this bus - produced a spurious release in the
     *  middle of a held finger. LVGL then saw press/release/press/release
     *  and no gesture ever fired.
     *
     *  Now: only a SUCCESSFUL read may change the state. A failed read
     *  holds whatever we last knew, so a dropped sample costs one stale
     *  frame instead of breaking the whole gesture.
     */
    static lv_indev_state_t last_state = LV_INDEV_STATE_REL;
    static lv_coord_t       last_x = 0, last_y = 0;

    if (Touch_Read_Data()) {
        if (touch_data.points != 0x00) {
            last_x     = touch_data.x;
            last_y     = touch_data.y;
            last_state = LV_INDEV_STATE_PR;
        } else {
            last_state = LV_INDEV_STATE_REL;
        }
#ifdef TOUCH_DEBUG
        static lv_indev_state_t dbg_prev = LV_INDEV_STATE_REL;
        if (last_state != dbg_prev) {
            printf("TOUCH %s X=%d Y=%d\r\n",
                   last_state == LV_INDEV_STATE_PR ? "PRESS  " : "RELEASE",
                   (int)last_x, (int)last_y);
            dbg_prev = last_state;
        }
#endif
    }
    // else: bus error - deliberately fall through holding the previous state.

    data->point.x = last_x;
    data->point.y = last_y;
    data->state   = last_state;

    // The CST820's own gesture byte is deliberately ignored: swipes are
    // detected from pointer motion in screen_manager.cpp, which is tunable
    // and does not depend on LVGL's internal gesture thresholds.
}

void example_increase_lvgl_tick(void *arg)
{
    /* Tell LVGL how many milliseconds has elapsed */
    lv_tick_inc(EXAMPLE_LVGL_TICK_PERIOD_MS);
}

void Lvgl_Init(void)
{
    lv_init();

    // Must run AFTER LCD_Init() has created the panel - setup() orders it
    // that way. Borrow the driver's two PSRAM framebuffers as LVGL's draw
    // buffers rather than allocating our own.
    esp_err_t err = esp_lcd_rgb_panel_get_frame_buffer(panel_handle, 2,
                                                       (void **)&fb0, (void **)&fb1);
    if (err != ESP_OK || fb0 == NULL || fb1 == NULL) {
        printf("ERROR: get_frame_buffer failed -> %s\r\n", esp_err_to_name(err));
        return;
    }

    const uint32_t px = ESP_PANEL_LCD_WIDTH * ESP_PANEL_LCD_HEIGHT;
    lv_disp_draw_buf_init(&disp_buf, fb0, fb1, px);
    printf("LVGL direct mode: 2 x %u KB PSRAM framebuffers as draw buffers\r\n",
           (unsigned)(px * sizeof(lv_color_t) / 1024));

    /* Initialize the display driver */
    static lv_disp_drv_t disp_drv;
    lv_disp_drv_init(&disp_drv);
    disp_drv.hor_res = ESP_PANEL_LCD_WIDTH;
    disp_drv.ver_res = ESP_PANEL_LCD_HEIGHT;
    disp_drv.flush_cb = flushDisplay;
    disp_drv.draw_buf = &disp_buf;

    /*  full_refresh = 1 is REQUIRED here, not an optimisation choice.
     *
     *  With two screen-sized buffers LVGL double-buffers: it renders a
     *  COMPLETE frame into the back buffer, then flush_cb hands that
     *  buffer to the panel as the new active framebuffer. Because every
     *  pixel is redrawn each frame, no region is ever stale, and because
     *  the swap happens whole-frame, nothing is half-written while the
     *  panel scans it. That is what removes both the flicker and the
     *  tearing.
     */
    disp_drv.full_refresh = 1;
    lv_disp_drv_register(&disp_drv);

    /* Initialize the input device driver (touchpad) */
    static lv_indev_drv_t indev_drv;
    lv_indev_drv_init(&indev_drv);
    indev_drv.type = LV_INDEV_TYPE_POINTER;
    indev_drv.read_cb = Lvgl_Touchpad_Read;
    lv_indev_drv_register(&indev_drv);

    /* Initialize LVGL tick timer */
    const esp_timer_create_args_t lvgl_tick_timer_args = {
        .callback = &example_increase_lvgl_tick,
        .name = "lvgl_tick"
    };
    esp_timer_handle_t lvgl_tick_timer = NULL;
    esp_timer_create(&lvgl_tick_timer_args, &lvgl_tick_timer);
    esp_timer_start_periodic(lvgl_tick_timer, EXAMPLE_LVGL_TICK_PERIOD_MS * 1000);

    /* ------------------ Set default background to black ------------------ */
    lv_obj_t * scr = lv_scr_act(); // Get active screen
    lv_obj_set_style_bg_color(scr, lv_color_black(), 0); // Set background color
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);       // Fully opaque
    
    printf("LVGL initialized successfully with optimized buffers\r\n");
}

void Lvgl_Loop(void)
{
    lv_timer_handler(); /* let the GUI do its work */
    // vTaskDelay(pdMS_TO_TICKS(5));
}