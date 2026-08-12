/******************************************************************
 *  Sky Radar - aircraft plan view screen
 *  File: src/screens/screen_planes.cpp
 ******************************************************************/

#include "screen_planes.h"
#include "screen_manager.h"
#include "../ui/sky_view.h"
#include "../ui/theme.h"
#include "../config/config.h"
#include "../core/sky_math.h"
#include "../core/tracked_objects.h"
#include "../net/net_task.h"
#include "../net/route_client.h"

#include <Arduino.h>
#include <math.h>

static Blip     s_blips[MAX_AIRCRAFT];
static char     s_labels[MAX_AIRCRAFT][16];
static uint16_t s_blip_count = 0;

// Parallel to s_blips: which aircraft each blip came from, so a tap can
// be resolved back to a stable ICAO24 hex.
static char     s_blip_hex[MAX_AIRCRAFT][7];


static const float ZOOM_KM[]      = PLAN_ZOOM_KM;
static const float SKY_ZOOM_ELV[] = PLANE_SKY_ZOOM_ELEV_DEG;

ScreenPlanes& ScreenPlanes::getInstance() {
    static ScreenPlanes instance;
    return instance;
}

float ScreenPlanes::rangeKm() const { return ZOOM_KM[zoom_idx]; }

int ScreenPlanes::zoomIndex() const {
    return sky_mode ? sky_zoom_idx : zoom_idx;
}

void ScreenPlanes::setZoomIndex(int idx) {
    if (sky_mode) {
        if (idx < 0) idx = 0;
        if (idx >= PLANE_SKY_ZOOM_COUNT) idx = PLANE_SKY_ZOOM_COUNT - 1;
        sky_zoom_idx = idx;
        if (sky) SkyView_SetScale(sky, SKY_ZOOM_ELV[sky_zoom_idx], "deg");
    } else {
        if (idx < 0) idx = 0;
        if (idx >= PLAN_ZOOM_COUNT) idx = PLAN_ZOOM_COUNT - 1;
        zoom_idx = idx;
        if (sky) SkyView_SetScale(sky, rangeKm(), "km");
    }
}

void ScreenPlanes::toggleViewMode() {
    sky_mode = !sky_mode;
    if (sky) {
        SkyView_SetMode(sky, sky_mode ? SKYVIEW_POLAR : SKYVIEW_PLAN);
        SkyView_SetScale(sky,
                         sky_mode ? SKY_ZOOM_ELV[sky_zoom_idx] : rangeKm(),
                         sky_mode ? "deg" : "km");
    }
    // Name the mode, otherwise the toggle is invisible until you notice
    // the geometry changed.
    if (lbl_title) lv_label_set_text(lbl_title, sky_mode ? "AIRCRAFT - SKY"
                                                         : "AIRCRAFT");
    last_update_ms = 0;     // reproject immediately
}

void ScreenPlanes::build() {
    zoom_idx = PLAN_ZOOM_DEFAULT;

    screen = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(screen, COL_SURFACE, 0);
    lv_obj_clear_flag(screen, LV_OBJ_FLAG_SCROLLABLE);

    sky = SkyView_Create(screen, SKYVIEW_PLAN);
    SkyView_SetScale(sky, rangeKm(), "km");
    ScreenManager::getInstance().attachGestures(sky);

    detail.create(screen);

    lbl_title = lv_label_create(screen);
    lv_label_set_text(lbl_title, "AIRCRAFT");
    lv_obj_set_style_text_font(lbl_title, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(lbl_title, COL_INK_MUTED, 0);
    lv_obj_align(lbl_title, LV_ALIGN_TOP_MID, 0, 8);
    ScreenManager::getInstance().attachPanelResetTap(lbl_title);

    lbl_zoom = lv_label_create(screen);
    lv_obj_set_style_text_font(lbl_zoom, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(lbl_zoom, COL_INK_MUTED, 0);
    lv_obj_align(lbl_zoom, LV_ALIGN_TOP_MID, 0, 26);

    /* Altitude legend. Altitude is a magnitude, so this is an ordinal
     * ramp of ONE hue - low is the darkest step, high the lightest -
     * and the legend states the bands so colour is never the only cue. */
    legend = lv_obj_create(screen);
    lv_obj_remove_style_all(legend);
    lv_obj_set_size(legend, 272, 20);
    lv_obj_align(legend, LV_ALIGN_CENTER, 0, 183);
    lv_obj_set_flex_flow(legend, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(legend, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(legend, LV_OBJ_FLAG_SCROLLABLE);

    struct { lv_color_t c; const char *t; } bands[3] = {
        { COL_ALT_LOW,  "<3km"  },
        { COL_ALT_MID,  "3-8km" },
        { COL_ALT_HIGH, ">8km"  },
    };
    for (int i = 0; i < 3; i++) {
        lv_obj_t *row = lv_obj_create(legend);
        lv_obj_remove_style_all(row);
        lv_obj_set_size(row, 76, 18);
        lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t *dot = lv_obj_create(row);
        lv_obj_remove_style_all(dot);
        lv_obj_set_size(dot, 8, 8);
        lv_obj_set_style_bg_color(dot, bands[i].c, 0);
        lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
        lv_obj_align(dot, LV_ALIGN_LEFT_MID, 0, 0);

        lv_obj_t *txt = lv_label_create(row);
        lv_label_set_text(txt, bands[i].t);
        lv_obj_set_style_text_font(txt, &lv_font_montserrat_12, 0);
        lv_obj_set_style_text_color(txt, COL_INK_MUTED, 0);
        lv_obj_align(txt, LV_ALIGN_LEFT_MID, 12, 0);
    }
}

void ScreenPlanes::show() {
    if (screen == nullptr) build();
    lv_scr_load(screen);
}

/*  Nearest-blip hit test.
 *
 *  Not per-blip click targets: a 13 px triangle is far smaller than a
 *  40 px fingertip, so exact hits would almost never land. Instead take
 *  the nearest blip within a forgiving radius.
 *
 *  Tested against the blips' RENDERED positions, because the user aims
 *  at what they can see - not at the freshly dead-reckoned target.
 */
void ScreenPlanes::handleTap(lv_coord_t x, lv_coord_t y) {
    int   best   = -1;
    float best_d = (float)BLIP_HIT_RADIUS_PX * BLIP_HIT_RADIUS_PX;

    for (uint16_t i = 0; i < s_blip_count; i++) {
        float dx = (float)x - s_blips[i].x;
        float dy = (float)y - s_blips[i].y;
        float d2 = dx * dx + dy * dy;
        if (d2 < best_d) { best_d = d2; best = i; }
    }

    if (best >= 0) {
        snprintf(sel_hex, sizeof(sel_hex), "%s", s_blip_hex[best]);
        has_selection = true;
        detail.show();

        // Kick off the route lookup. Non-blocking: this only queues the
        // callsign and wakes net_task, which does the actual HTTPS work.
        // The LVGL thread must never block on the network.
        const AcSnapshot *s = Store_LockAc();
        char callsign[9] = "";
        for (uint16_t i = 0; i < s->count; i++) {
            if (strcmp(s->ac[i].hex, sel_hex) == 0) {
                snprintf(callsign, sizeof(callsign), "%s", s->ac[i].flight);
                break;
            }
        }
        Store_UnlockAc();
        if (callsign[0]) Route_Request(callsign);
    } else {
        // Tapping empty sky dismisses - the natural gesture.
        has_selection = false;
        sel_hex[0]    = '\0';
        detail.hide();
    }

    last_update_ms = 0;      // refresh immediately, do not wait for the tick
}

void ScreenPlanes::update() {
    if (screen == nullptr) return;

    uint32_t now = millis();
    if (now - last_update_ms < UI_REFRESH_MS) return;
    last_update_ms = now;

    const float range_m = rangeKm() * 1000.0f;

    const AcSnapshot *s = Store_LockAc();

    /*  Age-based fade.
     *
     *  A fetch that returns nothing no longer wipes the store - the old
     *  aircraft stay and keep flying. That is only honest if the display
     *  shows they are getting old, so fade from full opacity at
     *  ADSB_STALE_MS down to 35% at 3x that age.
     */
    uint32_t snap_age = (s->fetch_ms == 0) ? 0 : (now - s->fetch_ms);
    lv_opa_t blip_opa = LV_OPA_COVER;
    if (snap_age > ADSB_STALE_MS) {
        uint32_t over = snap_age - ADSB_STALE_MS;
        uint32_t span = ADSB_STALE_MS * 2;
        uint32_t fade = (over > span) ? span : over;
        blip_opa = (lv_opa_t)(LV_OPA_COVER - (fade * (LV_OPA_COVER - 90)) / span);
    }

    s_blip_count = 0;
    uint16_t in_range = 0;
    bool     found_selected = false;

    for (uint16_t i = 0; i < s->count && s_blip_count < MAX_AIRCRAFT; i++) {
        const Aircraft *a = &s->ac[i];

        /* Dead reckoning: at 15 s between polls a 250 m/s airliner moves
         * 3.75 km, so without this the blips visibly jump. Only applied
         * when the API actually gave us a track. */
        float lat = a->lat, lon = a->lon, alt = a->alt_m;
        float dt  = (now - a->rx_ms) / 1000.0f;
        if (a->track_known && a->gs_ms > 1.0f && dt < (ADSB_STALE_MS / 1000.0f)) {
            SkyMath_DeadReckonAircraft(a->lat, a->lon, a->alt_m,
                                       a->gs_ms, a->track_deg, a->vrate_ms,
                                       dt, &lat, &lon, &alt);
        }

        SkyPos p;
        SkyMath_Project(lat, lon, alt, &p);

        float x, y;
        bool  visible;
        if (sky_mode) {
            // Polar: zenith at centre, the elevation floor at the rim.
            visible = SkyMath_ToPolarXY(&p, SKY_ZOOM_ELV[sky_zoom_idx],
                                        SKY_CX, SKY_CY, SKY_R_PX, &x, &y);
        } else {
            visible = SkyMath_ToPlanXY(&p, range_m,
                                       SKY_CX, SKY_CY, SKY_R_PX, &x, &y);
        }
        if (!visible) continue;
        in_range++;

        Blip *b = &s_blips[s_blip_count];
        b->x        = x;
        b->y        = y;
        b->color    = Theme_AltColor(a->alt_m, a->on_ground, a->alt_known);
        b->shape    = a->track_known ? MARK_ARROW : MARK_CIRCLE;
        b->size     = 13;
        b->opa      = blip_opa;
        b->rot_deg  = a->track_deg;
        b->halo     = false;
        b->selected = has_selection && strcmp(a->hex, sel_hex) == 0;

        // Remember which aircraft this blip is, for hit testing.
        snprintf(s_blip_hex[s_blip_count], sizeof(s_blip_hex[0]), "%s", a->hex);

        if (b->selected) {
            // Fill the detail panel from the ID-resolved aircraft. Done
            // here, inside the lock, while we have the record in hand.
            char v[32];
            const char *name = a->flight[0] ? a->flight : a->hex;

            // Route, if the lookup has landed. The airline from the route
            // database is better than our callsign-prefix guess, so prefer
            // it; fall back to `desc`/prefix while the lookup is in flight.
            RouteInfo route = {};
            bool have_route = a->flight[0] && Route_Lookup(a->flight, &route);
            const char *sub = a->airline[0] ? a->airline : a->type;
            if (have_route && route.state == ROUTE_OK && route.airline[0])
                sub = route.airline;

            detail.setTitle(name, sub,
                            Theme_AltColor(a->alt_m, a->on_ground, a->alt_known));
            detail.beginRows();

            if (have_route && route.state == ROUTE_OK) {
                snprintf(v, sizeof(v), "%s > %s", route.from_iata, route.to_iata);
                detail.addRow("ROUTE", v);
            } else if (have_route && route.state == ROUTE_PENDING) {
                detail.addRow("ROUTE", "looking up...");
            } else if (have_route) {
                detail.addRow("ROUTE", "unknown");
            } else {
                detail.addRow("ROUTE", "-");
            }

            if (a->alt_known) {
                snprintf(v, sizeof(v), "%.0f ft", a->alt_m / 0.3048f);
                detail.addRow(a->on_ground ? "ALTITUDE" : "ALTITUDE",
                              a->on_ground ? "on ground" : v);
            } else detail.addRow("ALTITUDE", "-");

            snprintf(v, sizeof(v), "%.0f kt", a->gs_ms / 0.514444f);
            detail.addRow("SPEED", a->gs_ms > 0 ? v : "-");

            snprintf(v, sizeof(v), "%.0f\xC2\xB0", a->track_deg);
            detail.addRow("HEADING", a->track_known ? v : "-");

            snprintf(v, sizeof(v), "%.0f km", a->dst_km);
            detail.addRow("DISTANCE", v);

            // Sixth and last row (DETAIL_MAX_ROWS = 6): climbing or
            // descending is the more interesting fact when it is
            // happening, otherwise fall back to the type code.
            if (fabsf(a->vrate_ms) > 0.5f) {
                snprintf(v, sizeof(v), "%s%.0f ft/m",
                         a->vrate_ms > 0 ? "+" : "", a->vrate_ms / 0.00508f);
                detail.addRow("CLIMB", v);
            } else {
                detail.addRow("TYPE", a->type[0] ? a->type : "-");
            }
            detail.endRows();
            found_selected = true;
        }

        // Coverage here is sparse - a handful of aircraft - so every one
        // can carry its callsign without crowding the disc.
        const char *tag = a->flight[0] ? a->flight : a->hex;
        snprintf(s_labels[s_blip_count], sizeof(s_labels[0]), "%s", tag);
        b->label = s_labels[s_blip_count];

        s_blip_count++;
    }

    uint16_t reported = s->reported;
    uint32_t age_ms   = (s->fetch_ms == 0) ? UINT32_MAX : (now - s->fetch_ms);
    bool     have_any = s->ok;
    Store_UnlockAc();

    // The selected aircraft may have left range or been dropped from the
    // feed. Say so rather than closing abruptly under the user's finger.
    if (has_selection && !found_selected) {
        detail.setTitle(sel_hex, "signal lost", COL_STATUS_WARN);
        detail.beginRows();
        detail.endRows();
    }

    /* ---- no lock held past here ---- */

    SkyView_SetBlips(sky, s_blips, s_blip_count);

    // Only rewrite the label when it changes - the setter invalidates
    // unconditionally otherwise.
    {
        static char prev_zoom[24] = "";
        char txt[24];
        if (sky_mode) snprintf(txt, sizeof(txt), "above %.0f\xC2\xB0",
                               SKY_ZOOM_ELV[sky_zoom_idx]);
        else          snprintf(txt, sizeof(txt), "%.0f km range", rangeKm());
        if (strcmp(txt, prev_zoom) != 0) {
            lv_label_set_text(lbl_zoom, txt);
            snprintf(prev_zoom, sizeof(prev_zoom), "%s", txt);
        }
    }

    NetStatus  n = NetTask_Status();
    char       status[56];
    lv_color_t col = COL_INK_MUTED;

    if (!n.online) {
        snprintf(status, sizeof(status), LV_SYMBOL_WARNING "  connecting to wifi");
        col = COL_STATUS_WARN;
    } else if (!have_any) {
        snprintf(status, sizeof(status), "looking for aircraft...");
    } else if (s_blip_count == 0) {
        // Genuinely normal here: ADS-B coverage over Kerala is thin, and
        // at the closer zoom levels an empty screen is the truth.
        snprintf(status, sizeof(status), "no aircraft within %.0f km", rangeKm());
    } else if (age_ms != UINT32_MAX && age_ms > ADSB_STALE_MS) {
        // Say so plainly rather than showing frozen blips as if live.
        snprintf(status, sizeof(status), "%u aircraft   STALE %us",
                 s_blip_count, (unsigned)(age_ms / 1000));
        col = COL_STATUS_WARN;
    } else {
        // Count DOWN to the next refresh. A countdown reads as "alive and
        // working"; counting up since the last fetch just reads as stale.
        int32_t left = (int32_t)(n.ac_next_ms - now);
        if (left < 0) left = 0;
        snprintf(status, sizeof(status), "%u aircraft   next %us",
                 s_blip_count, (unsigned)((left + 999) / 1000));
    }
    (void)reported;
    SkyView_SetStatus(sky, status, col);

    // Aircraft are dead-reckoned every frame, so this will legitimately
    // redraw while traffic is moving - but it still suppresses the repaint
    // when the sky is empty or nothing crossed a pixel boundary.
    SkyView_InvalidateIfChanged(sky);
}
