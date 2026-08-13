/******************************************************************
 *  Sky Radar - Screen Manager
 *  File: src/screens/screen_manager.h
 *
 *  Screens are created once and kept alive (never auto-deleted by
 *  lv_scr_load_anim) so the custom-draw sky views keep their state
 *  and we don't rebuild object trees on every swipe.
 *
 *  ALL of this runs on the LVGL thread (loopTask, core 1) only.
 *  Never call into here from net_task or the sensor tasks.
 ******************************************************************/

#ifndef SCREEN_MANAGER_H
#define SCREEN_MANAGER_H

#include <lvgl.h>

typedef enum {
    SCREEN_BOOT = 0,   // splash / status
    SCREEN_PLANES,     // plan view, aircraft
    SCREEN_SATS,       // polar sky view, satellites
    SCREEN_SPOTIFY     // now playing / remote control (optional)
} screen_type_t;

class ScreenManager {
public:
    static ScreenManager& getInstance();

    void init();
    void update();

    void show(screen_type_t screen);

    // Swipe left/right between the two radar screens. Screens are kept
    // alive (lv_scr_load_anim with auto_del = false).
    void nextScreen(bool forward);

    // Attach the shared gesture handler to a screen's sky object.
    // Left/right switches screens, up/down zooms the active one.
    void attachGestures(lv_obj_t *obj);

    /*  Make `obj` (the screen's title label) restart the RGB panel when
     *  tapped. If PSRAM bandwidth is ever starved long enough to desync
     *  the display, this recovers it without a power cycle.
     *
     *  The title is chosen because it cannot be hit by accident and does
     *  not collide with the sky disc's own gestures: long-press there is
     *  the category filter and double-tap is zoom reset.                */
    void attachPanelResetTap(lv_obj_t *obj);

    screen_type_t getCurrentScreen() const  { return current_screen; }
    screen_type_t getPreviousScreen() const { return previous_screen; }

private:
    ScreenManager() = default;
    ScreenManager(const ScreenManager&) = delete;
    ScreenManager& operator=(const ScreenManager&) = delete;

    screen_type_t current_screen  = SCREEN_BOOT;
    screen_type_t previous_screen = SCREEN_BOOT;
};

#endif // SCREEN_MANAGER_H
