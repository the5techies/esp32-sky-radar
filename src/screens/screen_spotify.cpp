/******************************************************************
 *  Sky Radar - Spotify screen
 *  File: src/screens/screen_spotify.cpp
 ******************************************************************/

#include "screen_spotify.h"

#ifdef SPOTIFY_CLIENT_ID

#include "screen_manager.h"
#include "../ui/theme.h"
#include "../net/spotify_client.h"
#include "../net/spotify_art.h"
#include "../core/crash_report.h"

#include <Arduino.h>
#include <math.h>
#include <string.h>

/*  ROUND-PANEL LAYOUT.  Centre (240,240), usable radius ~228 - only the
 *  inscribed circle physically exists, so every element must satisfy
 *  sqrt(x^2 + y^2) < 228 at its CORNERS, not just its centre.
 *
 *  The album cover is now a full-screen background, which freed the whole
 *  upper third that used to hold a 168 px art tile. The text block moved
 *  up into it and grew; nothing floats in dead space any more.
 *
 *  All y values are CENTER-relative. They form a chain - the play button
 *  is 86 px tall, so it claims 43 px either side of TRANSPORT_Y - and the
 *  vertical order below must stay monotonic:
 *
 *      LIKE_Y      -170   tick, alone at the top
 *      TITLE_Y      -78   28 pt
 *      ARTIST_Y     -40   20 pt
 *      ALBUM_Y      -12   14 pt
 *      VIZ_Y         20   visualiser strip
 *      PROG_Y        72   elapsed | strip | total, flanked by shuffle/repeat
 *      TRANSPORT_Y  140   prev / play / next        (97..183)
 *      DEVICE_Y     200   device readout            (193..207)
 */
#define LIKE_Y        (-170)
#define TITLE_Y       (-78)
#define ARTIST_Y      (-40)
#define ALBUM_Y       (-12)
#define VIZ_Y         (20)
#define PROG_Y        (72)
#define TRANSPORT_Y   (140)
#define DEVICE_Y      (200)

#define PROG_W        (180)                   // strip, centred
/*  Time centres. The strip spans x -90..+90 and the shuffle/repeat
 *  buttons occupy -192..-144 and +144..+192, so each label lives in the
 *  gap between them.
 *
 *  Spacing at PROG_Y, left to right:
 *      shuffle   -200..-152
 *      elapsed   -147..-109      (5 px clear of shuffle)
 *      strip      -90.. +90      (19 px clear of the time)
 *      total      109.. 147
 *      repeat     152.. 200
 *
 *  The side buttons moved out with the times; at SIDE_X 176 their far
 *  corners sit at radius 222, still inside the 228 usable radius.      */
#define TIME_X        (128)
#define TIME_W        (38)
#define SIDE_X        (176)                   // shuffle / repeat centres

// 240 = half the panel, so the arc's outer edge sits flush with the rim.
#define ARC_R         240

#define SPOTIFY_GREEN lv_color_hex(0x1DB954)

// Optimistic echo lifetime: how long the UI trusts its own guess before
// deferring to the server again. Two poll periods is enough for the
// command to land and be reflected.
#define OPT_HOLD_MS   (SPOTIFY_POLL_MS * 2)

static const uint8_t VIZ_BARS = 24;
static uint8_t       viz_h[VIZ_BARS];      // 0..100, current bar heights

ScreenSpotify& ScreenSpotify::getInstance() {
    static ScreenSpotify instance;
    return instance;
}

/* ---- visualiser --------------------------------------------------- *
 *  Drawn by us in one pass, updated only when the screen refreshes.
 *
 *  Deliberately NOT lv_anim: with full_refresh every animation frame
 *  rewrites the whole framebuffer, and LVGL animates at its 10 ms refresh
 *  period - 100 Hz of full-screen redraws, which is exactly what caused
 *  the panel flicker. This ties the motion to our own refresh instead.
 *
 *  Spotify exposes no audio or spectrum data, so this is decorative by
 *  necessity: a smoothed random walk that idles flat when paused.
 */
static void vizDrawCb(lv_event_t *e) {
    if (lv_event_get_code(e) != LV_EVENT_DRAW_MAIN) return;
    lv_obj_t      *obj = lv_event_get_target(e);
    lv_draw_ctx_t *dc  = lv_event_get_draw_ctx(e);

    lv_area_t a;
    lv_obj_get_coords(obj, &a);
    int w = lv_area_get_width(&a);
    int h = lv_area_get_height(&a);

    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = SPOTIFY_GREEN;
    d.bg_opa   = LV_OPA_70;
    d.radius   = 1;

    int bw  = 3;
    int gap = (w - VIZ_BARS * bw) / (VIZ_BARS - 1);

    for (int i = 0; i < VIZ_BARS; i++) {
        int bh = 2 + (viz_h[i] * (h - 2)) / 100;
        lv_area_t r;
        r.x1 = a.x1 + i * (bw + gap);
        r.x2 = r.x1 + bw - 1;
        r.y2 = a.y2;
        r.y1 = a.y2 - bh;
        lv_draw_rect(dc, &d, &r);
    }
}

static void vizStep(bool playing) {
    for (int i = 0; i < VIZ_BARS; i++) {
        if (!playing) {
            viz_h[i] = viz_h[i] > 6 ? viz_h[i] - 6 : 0;   // settle flat
            continue;
        }
        // Random walk with a centre pull, so bars wander without spiking.
        int delta  = (int)(esp_random() % 61) - 30;
        int target = (int)viz_h[i] + delta;
        if (target < 5)  target = 5;
        if (target > 95) target = 95;
        viz_h[i] = (uint8_t)((viz_h[i] * 2 + target) / 3);
    }
}

/*  ONE shared snapshot, never a local.
 *
 *  sizeof(SpotifyState) is ~3.9 KB - the 10-entry queue and 8-entry device
 *  arrays dominate it - and the LVGL task runs on an 8 KB stack. A local
 *  copy in update() plus a second one in openDevicePicker(), which
 *  update() calls, overflowed that stack and reset the board every time
 *  the device menu opened.
 *
 *  Everything in this file runs on the LVGL thread, so a single shared
 *  buffer is safe. Treat the reference as valid only until the next call.
 */
static SpotifyState& snap() {
    static SpotifyState s;
    Spotify_GetState(&s);
    return s;
}

/* ---- button callbacks --------------------------------------------- */

static void cbPlay(lv_event_t *e) {
    SpotifyState &st = snap();
    bool want = !st.is_playing;
    Spotify_CmdPlayPause(want);
    ScreenSpotify::getInstance().echoPlaying(want);
}
static void cbNext(lv_event_t *e)  { Spotify_CmdNext(); }
static void cbPrev(lv_event_t *e)  { Spotify_CmdPrev(); }

/*  INSTRUMENTED. Across every serial capture in this project, command
 *  types 1, 7 and 8 (play, shuffle, repeat) reach the network task and a
 *  LIKE - type 9 or 10 - never has. So the board dies HERE, on the LVGL
 *  thread, before anything is queued. These marks say exactly how far it
 *  gets; the breadcrumb survives the reset and prints on the next boot.
 */
static void cbLike(lv_event_t *e) {
    Serial.println("[ui] like: pressed");
    Crash_Mark("ui like enter", 0);

    SpotifyState &st = snap();
    Serial.printf("[ui] like: snapshot ok, liked=%d id='%s'\n",
                  (int)st.liked, st.track.track_id);
    Crash_Mark("ui like snap", (int)st.liked);

    bool want = !st.liked;
    Spotify_CmdLike(want);
    Crash_Mark("ui like queued", (int)want);
    Serial.println("[ui] like: queued");

    // Echo it, exactly as play/pause does. Painting the button directly is
    // not enough - update() repaints from server state within one frame,
    // which is why the tick used to light up and snap straight back.
    ScreenSpotify::getInstance().echoLiked(want);
    Serial.println("[ui] like: done");
}

static void cbShuffle(lv_event_t *e) {
    SpotifyState &st = snap();
    Spotify_CmdShuffle(!st.shuffle);
}

static void cbRepeat(lv_event_t *e) {
    SpotifyState &st = snap();
    // off -> context -> track -> off
    spot_repeat_t next = st.repeat == SPOT_REPEAT_OFF     ? SPOT_REPEAT_CONTEXT
                       : st.repeat == SPOT_REPEAT_CONTEXT ? SPOT_REPEAT_TRACK
                                                          : SPOT_REPEAT_OFF;
    Spotify_CmdRepeat(next);
}

// The rim arc is the volume control: a big, coarse target you can hit
// without looking, which is what volume wants.
static void cbVolume(lv_event_t *e) {
    lv_obj_t *a = lv_event_get_target(e);
    Spotify_CmdVolume((uint8_t)lv_arc_get_value(a));
}

// The strip above the transport row is the seek control.
static void cbSeek(lv_event_t *e) {
    lv_obj_t *s = lv_event_get_target(e);
    SpotifyState &st = snap();
    if (!st.can_seek || !st.duration_ms) return;
    uint32_t pos = (uint32_t)((uint64_t)lv_slider_get_value(s) * st.duration_ms / 1000);
    Spotify_CmdSeek(pos);
}

/* ---- construction -------------------------------------------------- */

static lv_obj_t *makeIconBtn(lv_obj_t *parent, const char *sym,
                             const lv_font_t *font, lv_coord_t size,
                             lv_coord_t x, lv_coord_t y, lv_event_cb_t cb,
                             void *user = nullptr) {
    lv_obj_t *b = lv_btn_create(parent);
    lv_obj_set_size(b, size, size);
    lv_obj_align(b, LV_ALIGN_CENTER, x, y);
    lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_border_width(b, 0, 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, user);

    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, sym);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, COL_INK, 0);
    lv_obj_center(l);
    return b;
}

void ScreenSpotify::build() {
    screen = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(screen, COL_SURFACE, 0);
    lv_obj_clear_flag(screen, LV_OBJ_FLAG_SCROLLABLE);

    // Gesture surface underneath everything. Buttons are real objects, so
    // taps on them never reach this.
    lv_obj_t *bg = lv_obj_create(screen);
    lv_obj_remove_style_all(bg);
    lv_obj_set_size(bg, SCR_W, SCR_H);
    lv_obj_center(bg);
    lv_obj_add_flag(bg, LV_OBJ_FLAG_CLICKABLE);
    ScreenManager::getInstance().attachGestures(bg);

    /*  Album art as a FULL-SCREEN BACKGROUND.
     *
     *  CREATION ORDER IS THE POINT. LVGL draws children in creation order,
     *  so this must come before every control - built after the arc, it
     *  painted straight over the volume ring and the ring vanished.
     *
     *  It goes after the gesture surface rather than before it because
     *  lv_img is not clickable: touches pass through it to the gesture
     *  layer regardless of which is on top, so ordering here costs
     *  nothing in interaction and buys the correct paint order.
     *
     *  The bitmap is already dimmed (see SPOT_ART_DIM) rather than being
     *  covered with a translucent scrim object - a scrim would mean
     *  alpha-blending the whole 480x480 on every redraw, on the same
     *  PSRAM bus the panel is scanning out of.                          */
    img_art = lv_img_create(screen);
    lv_obj_set_size(img_art, SCR_W, SCR_H);
    lv_obj_center(img_art);
    lv_obj_add_flag(img_art, LV_OBJ_FLAG_HIDDEN);

    /*  VOLUME around the rim. The whole edge of the disc is one big
     *  control - easy to hit without looking, and it frees the middle of
     *  the screen for the things that need precision.                   */
    arc_vol = lv_arc_create(screen);
    lv_obj_set_size(arc_vol, ARC_R * 2, ARC_R * 2);
    lv_obj_center(arc_vol);
    // The default theme puts padding on an arc, which would hold the
    // stroke off the rim. Strip it so the arc sits flush.
    lv_obj_set_style_pad_all(arc_vol, 0, LV_PART_MAIN);
    lv_arc_set_rotation(arc_vol, 270);
    lv_arc_set_bg_angles(arc_vol, 0, 360);
    lv_arc_set_range(arc_vol, 0, 100);   // percent, straight from Spotify
    lv_arc_set_value(arc_vol, 0);
    /*  Contrast against ARTWORK, not against a black screen.
     *
     *  The old 6 px dark-green track disappeared entirely once a cover
     *  sat behind it. The unfilled part is now black at 60% opacity - a
     *  groove that reads over a light sleeve as well as a dark one - and
     *  the filled part is full-strength Spotify green. Both are 10 px so
     *  the ring is legible from across a desk.                          */
    lv_obj_set_style_arc_width(arc_vol, 10, LV_PART_MAIN);
    lv_obj_set_style_arc_color(arc_vol, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_arc_opa(arc_vol, LV_OPA_60, LV_PART_MAIN);
    lv_obj_set_style_arc_width(arc_vol, 10, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(arc_vol, SPOTIFY_GREEN, LV_PART_INDICATOR);
    // No knob. The green fill already shows the level, and a dot riding
    // the rim reads as a stray pixel on a round panel rather than a handle.
    lv_obj_set_style_bg_opa(arc_vol, LV_OPA_TRANSP, LV_PART_KNOB);
    lv_obj_set_style_pad_all(arc_vol, 0, LV_PART_KNOB);
    lv_obj_add_event_cb(arc_vol, cbVolume, LV_EVENT_RELEASED, NULL);

    /*  ADV_HITTEST is essential here, not a refinement. The arc is 456 px
     *  across and sits ABOVE the gesture surface, and by default an arc's
     *  hit area is its whole bounding box - so it swallowed every touch in
     *  the middle of the screen and the long press never reached the
     *  gesture layer at all. With this flag lv_arc answers LV_EVENT_HIT_TEST
     *  itself and only claims touches on the ring band, letting everything
     *  inside fall through to the swipe/long-press handler.               */
    lv_obj_add_flag(arc_vol, LV_OBJ_FLAG_ADV_HITTEST);

    /* visualiser strip, just under the art */
    viz = lv_obj_create(screen);
    lv_obj_remove_style_all(viz);
    lv_obj_set_size(viz, 200, 26);
    lv_obj_align(viz, LV_ALIGN_CENTER, 0, VIZ_Y);
    lv_obj_clear_flag(viz, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(viz, vizDrawCb, LV_EVENT_DRAW_MAIN, NULL);

    /*  Text block. Widths are constrained and long-mode is DOT: the demo
     *  set neither, which is why long titles ran off the round edge.    */
    lbl_title = lv_label_create(screen);
    lv_obj_set_width(lbl_title, 380);
    lv_label_set_long_mode(lbl_title, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(lbl_title, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(lbl_title, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(lbl_title, COL_INK, 0);
    lv_obj_align(lbl_title, LV_ALIGN_CENTER, 0, TITLE_Y);
    lv_label_set_text(lbl_title, "-");

    lbl_artist = lv_label_create(screen);
    lv_obj_set_width(lbl_artist, 360);
    lv_label_set_long_mode(lbl_artist, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(lbl_artist, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(lbl_artist, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(lbl_artist, COL_INK, 0);
    lv_obj_align(lbl_artist, LV_ALIGN_CENTER, 0, ARTIST_Y);
    lv_label_set_text(lbl_artist, "");

    lbl_album = lv_label_create(screen);
    lv_obj_set_width(lbl_album, 340);
    lv_label_set_long_mode(lbl_album, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(lbl_album, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(lbl_album, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(lbl_album, COL_INK_DIM, 0);
    lv_obj_align(lbl_album, LV_ALIGN_CENTER, 0, ALBUM_Y);
    lv_label_set_text(lbl_album, "");

    /*  Elapsed and total BRACKET the strip on one row, the way a player
     *  normally reads: position on the left, duration on the right, bar
     *  centred between them.
     *
     *  Each is pushed toward the strip (right-aligned on the left, left-
     *  aligned on the right) so the numbers hug the bar as they grow,
     *  instead of drifting outward into the shuffle/repeat buttons at
     *  x -192..-144 and +144..+192.                                     */
    lbl_time = lv_label_create(screen);
    lv_obj_set_width(lbl_time, TIME_W);
    lv_obj_set_style_text_align(lbl_time, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_style_text_font(lbl_time, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(lbl_time, COL_INK_DIM, 0);
    lv_obj_align(lbl_time, LV_ALIGN_CENTER, -TIME_X, PROG_Y);

    lbl_total = lv_label_create(screen);
    lv_obj_set_width(lbl_total, TIME_W);
    lv_obj_set_style_text_align(lbl_total, LV_TEXT_ALIGN_LEFT, 0);
    lv_obj_set_style_text_font(lbl_total, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(lbl_total, COL_INK_DIM, 0);
    lv_obj_align(lbl_total, LV_ALIGN_CENTER, TIME_X, PROG_Y);
    lv_label_set_text(lbl_time, "0:00 / 0:00");

    buildTransport();

    lbl_device = lv_label_create(screen);
    lv_obj_set_width(lbl_device, 260);
    lv_label_set_long_mode(lbl_device, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(lbl_device, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(lbl_device, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(lbl_device, COL_INK_MUTED, 0);
    lv_obj_align(lbl_device, LV_ALIGN_CENTER, 0, DEVICE_Y);
    /*  Deliberately NOT clickable. It sits just below the volume slider,
     *  and with an extended hit area it kept swallowing presses meant for
     *  the slider. The device picker is reached by long-pressing anywhere
     *  on the background instead - a target that cannot be hit by
     *  accident, because it is everywhere the controls are not.         */
    lv_label_set_text(lbl_device, "");
}

void ScreenSpotify::buildTransport() {
    // Row of transport controls. Positions mirror the demo's spacing,
    // which the user was happy with.
    btn_prev = makeIconBtn(screen, LV_SYMBOL_PREV, &lv_font_montserrat_28,
                           64, -104, TRANSPORT_Y, cbPrev);
    btn_play = makeIconBtn(screen, LV_SYMBOL_PLAY, &lv_font_montserrat_40,
                           86, 0, TRANSPORT_Y, cbPlay);
    lbl_play = lv_obj_get_child(btn_play, 0);

    btn_next = makeIconBtn(screen, LV_SYMBOL_NEXT, &lv_font_montserrat_28,
                           64, 104, TRANSPORT_Y, cbNext);

    btn_shuffle = makeIconBtn(screen, LV_SYMBOL_SHUFFLE, &lv_font_montserrat_20,
                              48, -SIDE_X, PROG_Y, cbShuffle);
    btn_repeat  = makeIconBtn(screen, LV_SYMBOL_LOOP, &lv_font_montserrat_20,
                              48, SIDE_X, PROG_Y, cbRepeat);
    /*  Repeat has THREE states but LVGL has only one loop glyph, so
     *  repeat-all and repeat-one were indistinguishable. A small "1" sits
     *  in the hollow centre of the loop for repeat-one, which is the
     *  convention every music player uses. Hidden in the other two
     *  states, so repeat-all stays a plain loop.                        */
    lbl_rep_one = lv_label_create(btn_repeat);
    lv_label_set_text(lbl_rep_one, "1");
    lv_obj_set_style_text_font(lbl_rep_one, &lv_font_montserrat_12, 0);
    lv_obj_align(lbl_rep_one, LV_ALIGN_CENTER, 0, 1);
    lv_obj_add_flag(lbl_rep_one, LV_OBJ_FLAG_HIDDEN);
    // LVGL has no heart glyph; the tick reads as "saved to your library"
    // and stays consistent with the other symbol buttons.
    btn_like    = makeIconBtn(screen, LV_SYMBOL_OK, &lv_font_montserrat_20,
                              48, 0, LIKE_Y, cbLike);

    /*  Progress strip, sitting just above the transport row. Same size as
     *  the volume slider it replaces - volume moved out to the rim arc,
     *  which freed this spot for the thing you actually watch.
     *
     *  It is a slider, not a bar, because it doubles as the seek control. */
    bar_prog = lv_slider_create(screen);
    lv_obj_set_size(bar_prog, PROG_W, 8);
    lv_obj_center(bar_prog);
    lv_obj_align(bar_prog, LV_ALIGN_CENTER, 0, PROG_Y);
    lv_slider_set_range(bar_prog, 0, 1000);
    // Same treatment as the volume arc: a dark translucent groove, so it
    // stays legible whatever the cover behind it looks like.
    lv_obj_set_style_bg_color(bar_prog, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(bar_prog, LV_OPA_60, LV_PART_MAIN);
    lv_obj_set_style_bg_color(bar_prog, SPOTIFY_GREEN, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(bar_prog, COL_INK, LV_PART_KNOB);
    lv_obj_add_event_cb(bar_prog, cbSeek, LV_EVENT_RELEASED, NULL);
}

void ScreenSpotify::show() {
    if (screen == nullptr) build();
    lv_scr_load(screen);
}

void ScreenSpotify::echoLiked(bool liked) {
    opt_liked    = liked;
    opt_until_ms = millis() + OPT_HOLD_MS;
}

void ScreenSpotify::echoPlaying(bool playing) {
    opt_playing  = playing;
    opt_until_ms = millis() + OPT_HOLD_MS;
    if (lbl_play)
        lv_label_set_text(lbl_play, playing ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
}

/* ---- update -------------------------------------------------------- */

// Colour-only icon state. See the note at the call site on why this never
// touches lv_obj_set_style_opa.
/*  Three states, and only three:
 *      unsupported by the device -> dim grey, clearly inert
 *      active                    -> Spotify green
 *      otherwise                 -> WHITE
 *
 *  Idle used to be a muted grey, which over a dimmed album cover was hard
 *  to tell from the "unsupported" grey. White reads cleanly on any
 *  artwork and leaves green to mean exactly one thing: this is on.     */
static void setIcon(lv_obj_t *btn, bool active, bool supported) {
    if (!btn) return;
    lv_color_t c = !supported ? lv_color_hex(0x39413c)
                 : active     ? SPOTIFY_GREEN
                              : COL_INK;
    lv_obj_set_style_text_color(lv_obj_get_child(btn, 0), c, 0);
}

static void fmtTime(char *out, size_t n, uint32_t ms) {
    uint32_t s = ms / 1000;
    snprintf(out, n, "%lu:%02lu", (unsigned long)(s / 60), (unsigned long)(s % 60));
}

void ScreenSpotify::update() {
    if (screen == nullptr) return;

    uint32_t now = millis();
    if (now - last_update_ms < SPOTIFY_UI_REFRESH_MS) return;
    last_update_ms = now;

    SpotifyState &st = snap();

    /*  The list arrived after the picker was opened - rebuild it once.
     *  Deliberately only on empty -> non-empty, not on any change: a
     *  rebuild tears down whatever the finger is currently on, so it must
     *  happen at most once per open, not every time a device's volume
     *  makes the count wobble.                                          */
    if (overlay && overlay_is_queue &&
        shown_queue_count == 0 && st.queue_count > 0) {
        closeOverlay();
        openQueue();
        return;
    }
    if (overlay && overlay_is_devices &&
        shown_dev_count == 0 && st.device_count > 0) {
        closeOverlay();
        openDevicePicker();
        return;
    }

    if (st.auth == SPOT_AUTH_EXPIRED) {
        lv_label_set_text(lbl_title, "Spotify sign-in expired");
        lv_label_set_text(lbl_artist, "re-run tools/spotify_auth.py");
        lv_label_set_text(lbl_album, "");
        return;
    }

    if (!st.have_playback) {
        lv_label_set_text(lbl_title, "Nothing playing");
        // The most useful thing we can say: without an active device the
        // transport buttons cannot do anything at all.
        lv_label_set_text(lbl_artist, "hold anywhere to pick a device");
        lv_label_set_text(lbl_album, "");
        lv_label_set_text(lbl_time, "");
        lv_label_set_text(lbl_total, "");
        lv_label_set_text(lbl_device, "");
        lv_slider_set_value(bar_prog, 0, LV_ANIM_OFF);
        vizStep(false);
        lv_obj_invalidate(viz);
        return;
    }

    // Text only when the track actually changes - lv_label_set_text
    // invalidates unconditionally otherwise.
    if (strcmp(shown_track, st.track.track_id) != 0) {
        snprintf(shown_track, sizeof(shown_track), "%s", st.track.track_id);
        lv_label_set_text(lbl_title,  st.track.title[0]  ? st.track.title  : "-");
        lv_label_set_text(lbl_artist, st.track.artist);
        lv_label_set_text(lbl_album,  st.track.album);
    }

    uint32_t pos = Spotify_ProgressNowMs();
    // Never fight the finger: skip the write while either control is held.
    if (st.duration_ms && !lv_obj_has_state(bar_prog, LV_STATE_PRESSED)) {
        lv_slider_set_value(bar_prog,
                            (int32_t)((uint64_t)pos * 1000 / st.duration_ms),
                            LV_ANIM_OFF);
    }
    if (!lv_obj_has_state(arc_vol, LV_STATE_PRESSED))
        lv_arc_set_value(arc_vol, st.volume);

    char a[12], b[12];
    fmtTime(a, sizeof(a), pos);
    fmtTime(b, sizeof(b), st.duration_ms);
    lv_label_set_text(lbl_time,  a);
    lv_label_set_text(lbl_total, b);

    // Play/pause icon, unless an optimistic echo is still in force.
    bool show_playing = st.is_playing;
    if (now < opt_until_ms) show_playing = opt_playing;
    lv_label_set_text(lbl_play, show_playing ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);

    /*  Icon state is expressed ONLY through the label's colour, never with
     *  lv_obj_set_style_opa on the button.
     *
     *  Whole-object opacity forces LVGL to render that object into an
     *  intermediate layer and blend it, and on this panel that layer shows
     *  up as a visible rectangle behind the glyph - the "weird box" over
     *  shuffle and repeat. Recolouring a label is a plain draw with no
     *  compositing, so it leaves no artefact.
     *
     *  Three states, in priority order: unsupported by the device, active,
     *  and idle. Unsupported wins - an Echo Dot disallows shuffle and both
     *  repeat modes, and Spotify still answers 200 while the speaker
     *  ignores the change, so dimming is the only honest signal we have. */
    bool show_liked = st.liked;
    if (now < opt_until_ms) show_liked = opt_liked;
    setIcon(btn_like,    show_liked,                   true);
    setIcon(btn_shuffle, st.shuffle,                   st.can_shuffle);
    setIcon(btn_repeat,  st.repeat != SPOT_REPEAT_OFF, st.can_repeat);
    // The "1" only appears for repeat-ONE, and takes the same colour as
    // the loop it sits inside so the two read as a single icon.
    if (st.repeat == SPOT_REPEAT_TRACK) {
        lv_obj_clear_flag(lbl_rep_one, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_text_color(lbl_rep_one,
            st.can_repeat ? SPOTIFY_GREEN : lv_color_hex(0x39413c), 0);
    } else {
        lv_obj_add_flag(lbl_rep_one, LV_OBJ_FLAG_HIDDEN);
    }
    setIcon(btn_next,    false,                        st.can_next);
    setIcon(btn_prev,    false,                        st.can_prev);


    /*  A command that came back 404 means Spotify has no active device, so
     *  the press did nothing and the next poll silently undid the
     *  optimistic echo - which reads as a broken button. Say why, and
     *  point at the one control that fixes it.                          */
    if (st.no_active_device) {
        lv_label_set_text(lbl_device, LV_SYMBOL_WARNING "  no active device - hold to pick");
        lv_obj_set_style_text_color(lbl_device, COL_WARN, 0);
    } else {
        char dev[64];
        snprintf(dev, sizeof(dev), "%s", st.device_name);
        lv_label_set_text(lbl_device, dev);
        lv_obj_set_style_text_color(lbl_device, COL_INK_MUTED, 0);
    }

    /*  Album art is decoded on net_task; we only adopt the result when
     *  its generation counter moves. Calling lv_img_set_src every frame
     *  would invalidate the object 7 times a second for no reason.     */
    uint32_t art_gen = SpotifyArt_Generation();
    if (art_gen != shown_art_gen) {
        const void *dsc = SpotifyArt_Image();
        if (dsc) {
            lv_img_set_src(img_art, dsc);
            lv_obj_clear_flag(img_art, LV_OBJ_FLAG_HIDDEN);
        }
        shown_art_gen = art_gen;
    }

    vizStep(st.is_playing);
    lv_obj_invalidate(viz);
}

/* ---- overlays ------------------------------------------------------ */

static void cbCloseOverlay(lv_event_t *e) {
    ScreenSpotify::getInstance().closeOverlay();
}

static void cbPickDevice(lv_event_t *e) {
    const char *id = (const char *)lv_event_get_user_data(e);
    if (id && id[0]) Spotify_CmdTransfer(id);
    ScreenSpotify::getInstance().closeOverlay();
}

// Tap a queue row to jump straight to that track.
static void cbPickQueue(lv_event_t *e) {
    const char *track_id = (const char *)lv_event_get_user_data(e);
    if (track_id && track_id[0]) Spotify_CmdPlayTrack(track_id);
    ScreenSpotify::getInstance().closeOverlay();
}

/*  del_ASYNC, not lv_obj_del. Every caller of this reaches it from a click
 *  handler on a button INSIDE the overlay - the CLOSE button, or a device
 *  row. Deleting the tree synchronously frees the object LVGL is still
 *  dispatching the event on, and it carries on touching freed memory the
 *  moment the handler returns. That is the device-menu crash.
 *
 *  lv_obj_del_async defers the delete to the end of the LVGL cycle, once
 *  event dispatch has unwound. Clearing `overlay` here means a new one can
 *  be built immediately; the old tree disappears a few ms later.        */
void ScreenSpotify::closeOverlay() {
    if (overlay) { lv_obj_del_async(overlay); overlay = nullptr; }
    overlay_is_devices = false;
    overlay_is_queue   = false;
}

static lv_obj_t *makeOverlay(lv_obj_t *parent, const char *title) {
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_set_size(o, SCR_W, SCR_H);
    lv_obj_center(o);
    lv_obj_set_style_bg_color(o, COL_SURFACE, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(o, 0, 0);
    lv_obj_set_style_radius(o, 0, 0);
    lv_obj_set_style_pad_all(o, 0, 0);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_move_foreground(o);

    lv_obj_t *t = lv_label_create(o);
    lv_label_set_text(t, title);
    lv_obj_set_style_text_font(t, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(t, COL_INK, 0);
    lv_obj_align(t, LV_ALIGN_TOP_MID, 0, 46);
    return o;
}

static lv_obj_t *makeOverlayList(lv_obj_t *o) {
    lv_obj_t *list = lv_obj_create(o);
    lv_obj_set_size(list, 330, 260);
    lv_obj_align(list, LV_ALIGN_CENTER, 0, 6);
    lv_obj_set_style_bg_opa(list, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(list, 0, 0);
    lv_obj_set_style_pad_all(list, 0, 0);
    lv_obj_set_style_pad_row(list, 6, 0);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    // Consume vertical drags so scrolling here cannot zoom the screen behind.
    lv_obj_set_scroll_dir(list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_AUTO);
    return list;
}

static void addDoneButton(lv_obj_t *o) {
    lv_obj_t *done = lv_btn_create(o);
    lv_obj_set_size(done, 140, 40);
    lv_obj_align(done, LV_ALIGN_BOTTOM_MID, 0, -36);
    lv_obj_set_style_bg_color(done, lv_color_hex(0x1B3A52), 0);
    lv_obj_set_style_radius(done, 20, 0);
    lv_obj_add_event_cb(done, cbCloseOverlay, LV_EVENT_CLICKED, NULL);
    lv_obj_t *dl = lv_label_create(done);
    lv_label_set_text(dl, "CLOSE");
    lv_obj_set_style_text_font(dl, &lv_font_montserrat_16, 0);
    lv_obj_center(dl);
}

void ScreenSpotify::openDevicePicker() {
    if (overlay) { closeOverlay(); return; }

    Spotify_RequestDevices();          // refresh in the background
    overlay = makeOverlay(screen, "DEVICES");
    overlay_is_devices = true;

    lv_obj_t *hint = lv_label_create(overlay);
    lv_label_set_text(hint, "playback moves to the one you tap");
    lv_obj_set_style_text_font(hint, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(hint, COL_INK_MUTED, 0);
    lv_obj_align(hint, LV_ALIGN_TOP_MID, 0, 70);

    lv_obj_t *list = makeOverlayList(overlay);

    SpotifyState &st = snap();
    shown_dev_count = st.device_count;

    if (st.device_count == 0) {
        lv_obj_t *n = lv_label_create(list);
        lv_label_set_text(n, "Looking for devices...\nIf none appear, open\n"
                             "Spotify on a phone,\nspeaker or PC first.");
        lv_obj_set_style_text_font(n, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(n, COL_INK_MUTED, 0);
    }

    // Static so the click user_data stays valid after this function returns.
    static char ids[SPOTIFY_MAX_DEVICES][80];

    for (int i = 0; i < st.device_count; i++) {
        snprintf(ids[i], sizeof(ids[0]), "%s", st.devices[i].id);

        lv_obj_t *row = lv_btn_create(list);
        lv_obj_set_size(row, 320, 46);
        lv_obj_set_style_bg_color(row, lv_color_hex(0x14201a), 0);
        lv_obj_set_style_radius(row, 10, 0);
        lv_obj_add_event_cb(row, cbPickDevice, LV_EVENT_CLICKED, ids[i]);

        lv_obj_t *nm = lv_label_create(row);
        lv_obj_set_width(nm, 210);
        lv_label_set_long_mode(nm, LV_LABEL_LONG_DOT);
        lv_label_set_text(nm, st.devices[i].name);
        lv_obj_set_style_text_font(nm, &lv_font_montserrat_16, 0);
        lv_obj_set_style_text_color(nm,
            st.devices[i].active ? SPOTIFY_GREEN : COL_INK, 0);
        lv_obj_align(nm, LV_ALIGN_LEFT_MID, 6, -7);

        lv_obj_t *ty = lv_label_create(row);
        lv_label_set_text(ty, st.devices[i].type);
        lv_obj_set_style_text_font(ty, &lv_font_montserrat_12, 0);
        lv_obj_set_style_text_color(ty, COL_INK_MUTED, 0);
        lv_obj_align(ty, LV_ALIGN_LEFT_MID, 6, 12);
    }

    addDoneButton(overlay);
}

void ScreenSpotify::openQueue() {
    if (overlay) { closeOverlay(); return; }

    Spotify_RequestQueue();
    overlay = makeOverlay(screen, "UP NEXT");
    overlay_is_queue = true;
    lv_obj_t *list = makeOverlayList(overlay);

    SpotifyState &st = snap();
    shown_queue_count = st.queue_count;

    if (st.queue_count == 0) {
        lv_obj_t *n = lv_label_create(list);
        lv_label_set_text(n, "Queue is empty\nor still loading.");
        lv_obj_set_style_text_font(n, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(n, COL_INK_MUTED, 0);
    }

    /*  Static so the click user_data outlives this function. Same pattern
     *  as the device picker's id table.                                 */
    static char qids[SPOTIFY_MAX_QUEUE][24];

    for (int i = 0; i < st.queue_count; i++) {
        snprintf(qids[i], sizeof(qids[0]), "%s", st.queue[i].track_id);

        // A button, not a plain object: tapping jumps to that track.
        lv_obj_t *row = lv_btn_create(list);
        lv_obj_set_size(row, 320, 42);
        lv_obj_set_style_bg_color(row, lv_color_hex(0x14201a), 0);
        lv_obj_set_style_bg_opa(row, LV_OPA_40, 0);
        lv_obj_set_style_radius(row, 8, 0);
        lv_obj_set_style_border_width(row, 0, 0);
        lv_obj_set_style_shadow_width(row, 0, 0);
        lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
        if (qids[i][0])
            lv_obj_add_event_cb(row, cbPickQueue, LV_EVENT_CLICKED, qids[i]);

        lv_obj_t *nm = lv_label_create(row);
        lv_obj_set_width(nm, 300);
        lv_label_set_long_mode(nm, LV_LABEL_LONG_DOT);
        lv_label_set_text(nm, st.queue[i].title);
        lv_obj_set_style_text_font(nm, &lv_font_montserrat_16, 0);
        lv_obj_set_style_text_color(nm, COL_INK, 0);
        lv_obj_align(nm, LV_ALIGN_LEFT_MID, 0, -8);

        lv_obj_t *ar = lv_label_create(row);
        lv_obj_set_width(ar, 300);
        lv_label_set_long_mode(ar, LV_LABEL_LONG_DOT);
        lv_label_set_text(ar, st.queue[i].artist);
        lv_obj_set_style_text_font(ar, &lv_font_montserrat_12, 0);
        lv_obj_set_style_text_color(ar, COL_INK_MUTED, 0);
        lv_obj_align(ar, LV_ALIGN_LEFT_MID, 0, 11);
    }

    addDoneButton(overlay);
}

#endif  // SPOTIFY_CLIENT_ID
