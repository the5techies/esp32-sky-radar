/******************************************************************
 *  Sky Radar - Screen Manager
 *  File: src/screens/screen_manager.cpp
 ******************************************************************/

#include "screen_manager.h"
#include "screen_boot.h"
#include "screen_sats.h"
#include "screen_planes.h"
#include "screen_spotify.h"
#include "../core/tracked_objects.h"
#include "../drivers/Display_ST7701.h"
#include "../net/net_task.h"

#include <Arduino.h>

ScreenManager& ScreenManager::getInstance() {
    static ScreenManager instance;
    return instance;
}

/* ---- swipe detection --------------------------------------------- *
 *  Manual PRESSED/RELEASED delta tracking, NOT LVGL's LV_EVENT_GESTURE.
 *
 *  LVGL's gesture detection needs a clean continuous press and its
 *  thresholds are internal and awkward to tune. On this panel the touch
 *  controller drops samples, so we track the press ourselves: record the
 *  start point, measure the displacement at release, and require it to
 *  exceed SWIPE_THRESHOLD_PX. The dominant axis wins.
 *
 *  Anything under the threshold is left alone so it stays a tap - that is
 *  what phase 5's blip selection will use.
 *
 *  The panel is single-touch (CST820_LCD_TOUCH_MAX_POINTS = 1), so pinch
 *  is physically impossible; vertical swipe carries zoom instead.       */
#define SWIPE_THRESHOLD_PX  50

static lv_coord_t touch_start_x  = 0;
static lv_coord_t touch_start_y  = 0;
static uint32_t   touch_start_ms = 0;
static bool       touch_active   = false;

// Set once the long press has fired for the current touch, so it cannot
// fire twice and so the eventual release is not also treated as a tap.
static bool       long_fired     = false;

static void zoomActiveScreen(bool in) {
    ScreenManager &sm = ScreenManager::getInstance();

#ifdef SPOTIFY_CLIENT_ID
    /*  On Spotify there is nothing to zoom, so the vertical axis is free:
     *  swipe UP opens the queue, swipe DOWN closes it. That mirrors the
     *  "pull up for what's next" gesture people already know, and it was
     *  previously dead - vertical swipes on this screen did nothing.   */
    if (sm.getCurrentScreen() == SCREEN_SPOTIFY) {
        if (in) ScreenSpotify::getInstance().openQueue();
        else    ScreenSpotify::getInstance().closeOverlay();
        return;
    }
#endif

    if (sm.getCurrentScreen() == SCREEN_SATS) {
        // Zooming "in" raises the elevation floor: fewer, higher objects.
        ScreenSats &s = ScreenSats::getInstance();
        s.setZoomIndex(s.zoomIndex() + (in ? 1 : -1));
    } else if (sm.getCurrentScreen() == SCREEN_PLANES) {
        // Zooming "in" shrinks the range ring, so the index goes DOWN.
        ScreenPlanes &p = ScreenPlanes::getInstance();
        p.setZoomIndex(p.zoomIndex() + (in ? -1 : 1));
    }
}

// Long press acts on whichever screen is showing. Fires WHILE the finger
// is still down - see the note in swipeCb.
static void fireLongPress() {
    ScreenManager &sm = ScreenManager::getInstance();

    // Every screen must do SOMETHING here - a gesture that silently does
    // nothing reads as a broken panel.
    if (sm.getCurrentScreen() == SCREEN_SATS) {
        ScreenSats::getInstance().openCategoryFilter();
    } else if (sm.getCurrentScreen() == SCREEN_PLANES) {
        // Plan view answers "where is it"; sky view answers "where do I
        // look up to see it".
        ScreenPlanes::getInstance().toggleViewMode();
    }
#ifdef SPOTIFY_CLIENT_ID
    else if (sm.getCurrentScreen() == SCREEN_SPOTIFY) {
        // The device picker is what makes the transport buttons work at
        // all: with no active device Spotify has nowhere to send them.
        ScreenSpotify::getInstance().openDevicePicker();
    }
#endif
}

/*  One place decides what a touch meant, so a swipe can never also fire a
 *  tap and a long press can never also open a detail panel - the kind of
 *  double-firing that made the earlier LV_EVENT_GESTURE version unusable.
 *
 *  The long press fires on PRESSING (repeatedly dispatched while the
 *  finger is down) rather than on release, so it triggers as soon as the
 *  hold time is reached and you can keep your finger there. `long_fired`
 *  then swallows the eventual release.
 */
static void swipeCb(lv_event_t *e) {
    lv_indev_t *indev = lv_indev_get_act();
    if (!indev) return;

    lv_point_t p;
    lv_indev_get_point(indev, &p);

    lv_event_code_t code = lv_event_get_code(e);

    if (code == LV_EVENT_PRESSED) {
        touch_start_x  = p.x;
        touch_start_y  = p.y;
        touch_start_ms = millis();
        touch_active   = true;
        long_fired     = false;
        return;
    }

    // Finger dragged off the object entirely - abandon the gesture.
    if (code == LV_EVENT_PRESS_LOST) {
        touch_active = false;
        return;
    }

    if (code == LV_EVENT_PRESSING) {
        if (!touch_active || long_fired) return;

        // Only a STATIONARY hold counts. Moving means the user is
        // swiping, and that must not be hijacked mid-drag.
        int dx = p.x - touch_start_x;
        int dy = p.y - touch_start_y;
        if (abs(dx) >= SWIPE_THRESHOLD_PX || abs(dy) >= SWIPE_THRESHOLD_PX) return;

        if (millis() - touch_start_ms >= LONG_PRESS_MS) {
            long_fired = true;
            fireLongPress();
        }
        return;
    }

    if (code != LV_EVENT_RELEASED || !touch_active) return;
    touch_active = false;

    // The long press already acted on this touch; the release is just the
    // finger coming off.
    if (long_fired) { long_fired = false; return; }

    int dx = p.x - touch_start_x;
    int dy = p.y - touch_start_y;

    ScreenManager &sm = ScreenManager::getInstance();

    if (abs(dx) >= SWIPE_THRESHOLD_PX || abs(dy) >= SWIPE_THRESHOLD_PX) {
        if (abs(dx) >= abs(dy)) sm.nextScreen(dx < 0);    // drag left -> next screen
        else                    zoomActiveScreen(dy < 0);  // drag up   -> zoom in
        return;
    }

    // Otherwise it is a tap: select the nearest blip, or dismiss if the
    // tap landed on empty sky.
    if (sm.getCurrentScreen() == SCREEN_SATS) {
        ScreenSats::getInstance().handleTap(p.x, p.y);
    } else if (sm.getCurrentScreen() == SCREEN_PLANES) {
        ScreenPlanes::getInstance().handleTap(p.x, p.y);
    }
}

void ScreenManager::attachGestures(lv_obj_t *obj) {
    if (!obj) return;
    lv_obj_add_event_cb(obj, swipeCb, LV_EVENT_PRESSED,    NULL);
    // PRESSING is dispatched repeatedly while the finger is down; it is
    // what lets the long press fire without waiting for a release.
    lv_obj_add_event_cb(obj, swipeCb, LV_EVENT_PRESSING,   NULL);
    lv_obj_add_event_cb(obj, swipeCb, LV_EVENT_PRESS_LOST, NULL);
    lv_obj_add_event_cb(obj, swipeCb, LV_EVENT_RELEASED,   NULL);
}

static void panelResetCb(lv_event_t *e) {
    Serial.println("[ui] title tapped - restarting RGB panel");
    LCD_RestartPanel();
}

void ScreenManager::attachPanelResetTap(lv_obj_t *obj) {
    if (!obj) return;
    lv_obj_add_flag(obj, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(obj, 24);   // a label is a thin target
    lv_obj_add_event_cb(obj, panelResetCb, LV_EVENT_CLICKED, NULL);
}

/* ---- lifecycle --------------------------------------------------- */

void ScreenManager::init() {
    current_screen  = SCREEN_BOOT;
    previous_screen = SCREEN_BOOT;
    ScreenBoot::getInstance().show();
}

void ScreenManager::update() {
    // Leave the splash automatically as soon as there is something to
    // show - satellites usually arrive first, aircraft sometimes.
    if (current_screen == SCREEN_BOOT) {
        const SatSnapshot *s = Store_LockSats();
        bool have_sats = (s->count > 0);
        Store_UnlockSats();

        if (have_sats) {
            show(SCREEN_SATS);
        } else {
            const AcSnapshot *a = Store_LockAc();
            bool have_ac = (a->count > 0);
            Store_UnlockAc();
            if (have_ac) show(SCREEN_PLANES);
        }
    }

    switch (current_screen) {
        case SCREEN_BOOT:   ScreenBoot::getInstance().update();   break;
        case SCREEN_SATS:   ScreenSats::getInstance().update();   break;
        case SCREEN_PLANES: ScreenPlanes::getInstance().update(); break;
#ifdef SPOTIFY_CLIENT_ID
        case SCREEN_SPOTIFY: ScreenSpotify::getInstance().update(); break;
#endif
        default: break;
    }
}

void ScreenManager::nextScreen(bool forward) {
    if (current_screen == SCREEN_BOOT) return;   // nothing to swipe between yet

    /*  Rotation order. Spotify is only in the ring when it is configured,
     *  so a build without Spotify credentials still swipes cleanly between
     *  the two sky screens.                                              */
#ifdef SPOTIFY_CLIENT_ID
    static const screen_type_t ring[] = { SCREEN_SATS, SCREEN_PLANES, SCREEN_SPOTIFY };
#else
    static const screen_type_t ring[] = { SCREEN_SATS, SCREEN_PLANES };
#endif
    const int n = (int)(sizeof(ring) / sizeof(ring[0]));

    int idx = 0;
    for (int i = 0; i < n; i++) if (ring[i] == current_screen) idx = i;
    idx = (idx + (forward ? 1 : n - 1)) % n;

    screen_type_t target = ring[idx];
    previous_screen = current_screen;
    current_screen  = target;

    // Stand the sky feeds down on Spotify so button presses are not queued
    // behind an uninterruptible fetch. See NetTask_SetSkyPaused.
    NetTask_SetSkyPaused(target == SCREEN_SPOTIFY);

    lv_obj_t *obj = nullptr;
    switch (target) {
        case SCREEN_SATS:    obj = ScreenSats::getInstance().screenObj();   break;
        case SCREEN_PLANES:  obj = ScreenPlanes::getInstance().screenObj(); break;
#ifdef SPOTIFY_CLIENT_ID
        case SCREEN_SPOTIFY: obj = ScreenSpotify::getInstance().screenObj(); break;
#endif
        default: break;
    }

    // First visit to this screen - build it. Call the screen's own show()
    // directly, NOT ScreenManager::show(), which early-returns because
    // current_screen has already been set to the target above.
    if (!obj) {
        switch (target) {
            case SCREEN_SATS:    ScreenSats::getInstance().show();    break;
            case SCREEN_PLANES:  ScreenPlanes::getInstance().show();  break;
#ifdef SPOTIFY_CLIENT_ID
            case SCREEN_SPOTIFY: ScreenSpotify::getInstance().show(); break;
#endif
            default: break;
        }
        return;
    }

    // auto_del = false is essential: these screens are created once and
    // reused, so LVGL must not free them on transition.
    lv_scr_load_anim(obj,
                     forward ? LV_SCR_LOAD_ANIM_MOVE_LEFT
                             : LV_SCR_LOAD_ANIM_MOVE_RIGHT,
                     250, 0, false);
}

void ScreenManager::show(screen_type_t screen) {
    if (screen == current_screen) return;

    previous_screen = current_screen;
    current_screen  = screen;

    NetTask_SetSkyPaused(screen == SCREEN_SPOTIFY);

    switch (screen) {
        case SCREEN_BOOT:   ScreenBoot::getInstance().show();   break;
        case SCREEN_SATS:   ScreenSats::getInstance().show();   break;
        case SCREEN_PLANES: ScreenPlanes::getInstance().show(); break;
#ifdef SPOTIFY_CLIENT_ID
        case SCREEN_SPOTIFY: ScreenSpotify::getInstance().show(); break;
#endif
        default: break;
    }
}
