/******************************************************************
 *  Sky Radar - Spotify screen
 *  File: src/screens/screen_spotify.h
 *
 *  Third screen in the swipe rotation. A remote control for whatever is
 *  already playing - the ESP32 cannot be a Spotify playback device.
 *
 *  Two rules drive the implementation:
 *
 *  1. OPTIMISTIC UI. A command is a ~1.5 s TLS round trip, so a press
 *     updates the display immediately and the next poll reconciles.
 *     Without this every button feels broken.
 *
 *  2. CONTROLLED REDRAW RATE. We run full_refresh, so any animation
 *     rewrites the whole 450 KB framebuffer - that is what caused the
 *     display flicker. The visualiser is therefore drawn by us at a
 *     fixed low rate, NOT via lv_anim, and text uses ellipsis rather
 *     than scrolling marquees.
 *
 *  LVGL thread only.
 ******************************************************************/

#pragma once

#include <lvgl.h>
#include <stdint.h>
#include "../config/config.h"

#ifdef SPOTIFY_CLIENT_ID

class ScreenSpotify {
public:
    static ScreenSpotify& getInstance();

    void show();
    void update();

    lv_obj_t *screenObj() { return screen; }

    // Long press opens the device picker - without an active device none
    // of the transport controls do anything.
    void openDevicePicker();
    void openQueue();
    bool overlayOpen() const { return overlay != nullptr; }
    void closeOverlay();

    /*  Optimistic echo. A command is a ~1.5 s round trip, so the button
     *  reflects the intent at once and the next poll confirms it. Without
     *  this the UI feels dead on every press.                          */
    void echoPlaying(bool playing);
    void echoLiked(bool liked);

private:
    ScreenSpotify() = default;
    ScreenSpotify(const ScreenSpotify&) = delete;
    ScreenSpotify& operator=(const ScreenSpotify&) = delete;

    void build();
    void buildTransport();

    lv_obj_t *screen      = nullptr;
    lv_obj_t *img_art     = nullptr;   // full-screen cover, behind everything
    lv_obj_t *arc_vol     = nullptr;   // VOLUME around the rim
    lv_obj_t *bar_prog    = nullptr;   // progress strip above the transport
    lv_obj_t *lbl_title   = nullptr;
    lv_obj_t *lbl_artist  = nullptr;
    lv_obj_t *lbl_album   = nullptr;
    lv_obj_t *lbl_time    = nullptr;   // elapsed, left of the strip
    lv_obj_t *lbl_total   = nullptr;   // duration, right of the strip
    lv_obj_t *lbl_device  = nullptr;
    lv_obj_t *btn_play    = nullptr;
    lv_obj_t *lbl_play    = nullptr;
    lv_obj_t *btn_prev    = nullptr;
    lv_obj_t *btn_next    = nullptr;
    lv_obj_t *btn_like    = nullptr;
    lv_obj_t *btn_shuffle = nullptr;
    lv_obj_t *btn_repeat  = nullptr;
    lv_obj_t *lbl_rep_one = nullptr;   // the "1" shown for repeat-one only
    lv_obj_t *viz         = nullptr;   // custom-drawn spectrum
    lv_obj_t *overlay     = nullptr;   // device picker / queue

    // Optimistic echoes: what the UI is showing until the poll agrees.
    bool     opt_playing  = false;
    bool     opt_liked    = false;
    uint32_t opt_until_ms = 0;

    char     shown_track[24] = "";
    uint32_t last_update_ms  = 0;
    uint32_t shown_art_gen   = 0;      // last album-art generation adopted

    /*  The device list is fetched on net_task, so it is still empty the
     *  moment the picker opens. Remember what the open overlay was built
     *  from and rebuild it once the real list arrives - otherwise the
     *  first open always reads "No devices found".                      */
    bool     overlay_is_devices = false;
    uint16_t shown_dev_count    = 0;
    // Same story for the queue: Spotify_RequestQueue() is asynchronous, so
    // the first open shows "still loading" and used to stay that way.
    bool     overlay_is_queue   = false;
    uint16_t shown_queue_count  = 0;
};

#endif  // SPOTIFY_CLIENT_ID
