/******************************************************************
 *  Sky Radar - the sky view widget
 *  File: src/ui/sky_view.h
 *
 *  ONE lv_obj with a custom LV_EVENT_DRAW_MAIN handler that draws the
 *  rings, the compass rose and every blip in a single pass.
 *
 *  Why not one lv_obj per blip: moving an object invalidates its old
 *  area AND its new one, so 80 blips means 160 invalid areas. That
 *  blows past LV_INV_BUF_SIZE (32), at which point LVGL gives up and
 *  redraws the whole screen anyway - so you pay the full-screen cost
 *  PLUS 80 objects of layout, style lookup and invalidation
 *  bookkeeping. Why not lv_canvas: 480x480x2 B = 450 KB, and you
 *  render everything twice.
 *
 *  Two projection modes share the ENU maths in sky_math:
 *      POLAR - satellites. Zenith centre, horizon rim, N up.
 *      PLAN  - aircraft (phase 4). Top-down, range rings in km.
 *
 *  Everything here runs on the LVGL thread only.
 ******************************************************************/

#pragma once

#include <lvgl.h>
#include <stdint.h>

typedef enum {
    SKYVIEW_POLAR = 0,
    SKYVIEW_PLAN
} skyview_mode_t;

// One blip, already projected to screen space AND styled by the owning
// screen. The widget just draws what it is told - it holds no knowledge
// of satellites or aircraft.
struct Blip {
    float        x, y;
    lv_color_t   color;
    uint8_t      shape;     // mark_shape_t
    uint8_t      size;      // diameter in px
    uint8_t      opa;       // LV_OPA_*: fades as the data goes stale
    float        rot_deg;   // MARK_ARROW only: 0 = pointing North
    const char  *label;     // non-NULL = draw it (used sparingly)
    bool         selected;
    bool         halo;      // extra ring: "worth noticing"
};

lv_obj_t *SkyView_Create(lv_obj_t *parent, skyview_mode_t mode);

// Switch projection at runtime. Changes how the ring scale is annotated
// (degrees of elevation vs km of range) and forces a redraw.
void SkyView_SetMode(lv_obj_t *obj, skyview_mode_t mode);

// Hand the widget the blips to draw this frame. The array must stay
// valid until the next call - screens keep it in a static buffer.
void SkyView_SetBlips(lv_obj_t *obj, const Blip *blips, uint16_t count);

// Ring scale annotation: elevation degrees (POLAR) or km (PLAN).
void SkyView_SetScale(lv_obj_t *obj, float floor_or_range, const char *unit);

// Status line drawn at the bottom of the disc.
void SkyView_SetStatus(lv_obj_t *obj, const char *text, lv_color_t color);

/*  Redraw ONLY if something actually changed since the last frame.
 *
 *  The whole 480x480 disc used to be invalidated 10x/second regardless -
 *  20 chunked internal-to-PSRAM copies per frame, competing with the
 *  panel's own ~32 MB/s scanout off the same bus. Between fetches
 *  (20-60 s apart) almost nothing moves, so nearly all of that was
 *  wasted bus pressure.
 *
 *  Hashes the blip set (count, integer position, colour, shape, label
 *  presence) plus the status line, and invalidates only on a change.
 *  Returns true if a redraw was actually requested.                     */
bool SkyView_InvalidateIfChanged(lv_obj_t *obj);

// Unconditional redraw - use after a zoom or screen change.
void SkyView_Invalidate(lv_obj_t *obj);
