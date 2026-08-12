/******************************************************************
 *  Sky Radar - aircraft plan view screen
 *  File: src/screens/screen_planes.h
 *
 *  A top-down plan view, NOT a polar sky view - deliberately.
 *
 *  An airliner at 11 km sitting 50 km away is only 12 degrees above the
 *  horizon; at 100 km it is 6 degrees. On a polar plot that crams ~93%
 *  of the traffic into the outer 15% of the disc, unreadable and
 *  untappable. A plan view spreads it across the whole disc, shows
 *  distance directly, and lets a rotated triangle carry heading - which
 *  a polar plot cannot express at all.
 *
 *  LVGL thread only.
 ******************************************************************/

#pragma once

#include <lvgl.h>
#include <stdint.h>
#include "../ui/detail_panel.h"

class ScreenPlanes {
public:
    static ScreenPlanes& getInstance();

    void show();
    void update();

    lv_obj_t *screenObj() { return screen; }

    void  setZoomIndex(int idx);
    int   zoomIndex() const;
    float rangeKm() const;

    /*  Toggle between the top-down PLAN view and a POLAR sky view.
     *
     *  Plan view answers "where is it"; sky view answers "where do I look
     *  up to see it". Plan is the default because aircraft sit at low
     *  elevation and crowd the rim of a polar plot - but for something
     *  close enough to spot, the sky view is the one you want.
     */
    void toggleViewMode();

    // Select the nearest aircraft to (x,y) within BLIP_HIT_RADIUS_PX, or
    // clear the selection if the tap landed on empty sky.
    void handleTap(lv_coord_t x, lv_coord_t y);

private:
    ScreenPlanes() = default;
    ScreenPlanes(const ScreenPlanes&) = delete;
    ScreenPlanes& operator=(const ScreenPlanes&) = delete;

    void build();

    lv_obj_t *screen    = nullptr;
    lv_obj_t *sky       = nullptr;
    lv_obj_t *legend    = nullptr;
    lv_obj_t *lbl_zoom  = nullptr;
    lv_obj_t *lbl_title = nullptr;

    DetailPanel detail;

    // Selection is held by ICAO24 hex, never by array index: the aircraft
    // array is rebuilt and reordered on every fetch, so an index would
    // silently start pointing at a different aircraft.
    char     sel_hex[7]     = "";
    bool     has_selection  = false;

    // Separate zoom index per mode, so switching modes does not leave you
    // at a nonsensical zoom (a km index means nothing as an elevation).
    bool     sky_mode       = false;   // false = PLAN, true = POLAR
    int      zoom_idx       = 0;       // PLAN:  index into PLAN_ZOOM_KM
    int      sky_zoom_idx   = 0;       // POLAR: index into PLANE_SKY_ZOOM_ELEV_DEG
    uint32_t last_update_ms = 0;
};
