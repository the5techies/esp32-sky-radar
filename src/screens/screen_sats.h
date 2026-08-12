/******************************************************************
 *  Sky Radar - satellite sky view screen
 *  File: src/screens/screen_sats.h
 *
 *  Polar sky plot: zenith at the centre, the display floor at the rim,
 *  North up. Satellites genuinely span 20-90 degrees of elevation, so
 *  they fill the disc properly - which is exactly why aircraft get a
 *  plan view instead (see screen_planes, phase 4).
 *
 *  LVGL thread only.
 ******************************************************************/

#pragma once

#include <lvgl.h>
#include <stdint.h>
#include "../ui/detail_panel.h"

class ScreenSats {
public:
    static ScreenSats& getInstance();

    void show();
    void update();

    lv_obj_t *screenObj() { return screen; }

    // Zoom = which minimum elevation is displayed. Index into
    // SKY_ZOOM_ELEV_DEG. Phase 4 wires this to vertical swipes.
    void  setZoomIndex(int idx);
    int   zoomIndex() const { return zoom_idx; }
    float floorDeg() const;

    // Select the nearest satellite within BLIP_HIT_RADIUS_PX, or clear.
    void handleTap(lv_coord_t x, lv_coord_t y);

    // Long-press: choose which N2YO categories to fetch. Each enabled
    // category costs one API call per rotation, so fewer = fresher.
    void openCategoryFilter();

private:
    ScreenSats() = default;
    ScreenSats(const ScreenSats&) = delete;
    ScreenSats& operator=(const ScreenSats&) = delete;

    void build();

    lv_obj_t *screen   = nullptr;
    lv_obj_t *sky      = nullptr;
    lv_obj_t *legend   = nullptr;
    lv_obj_t *lbl_zoom = nullptr;

    DetailPanel detail;
    lv_obj_t   *filter_overlay = nullptr;

    // Selected by NORAD id, never by array index - the satellite array is
    // rebuilt on every category merge.
    uint32_t sel_norad     = 0;
    bool     has_selection = false;

    int      zoom_idx       = 0;
    uint32_t last_update_ms = 0;
};
