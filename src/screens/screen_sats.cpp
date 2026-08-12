/******************************************************************
 *  Sky Radar - satellite sky view screen
 *  File: src/screens/screen_sats.cpp
 ******************************************************************/

#include "screen_sats.h"
#include "screen_manager.h"
#include "../ui/sky_view.h"
#include "../ui/theme.h"
#include "../config/config.h"
#include "../core/sky_math.h"
#include "../core/tracked_objects.h"
#include "../net/net_task.h"

#include <Arduino.h>
#include <math.h>

// Blips handed to the widget. Static so the pointer stays valid between
// frames, and so we never allocate on the LVGL thread.
static Blip     s_blips[SAT_MAX_DRAWN];
static char     s_labels[8][26];      // only the top few get labelled
static uint16_t s_blip_count = 0;

// Parallel to s_blips, so a tap resolves to a stable NORAD id.
static uint32_t s_blip_norad[SAT_MAX_DRAWN];

static const float ZOOM_ELEV[] = SKY_ZOOM_ELEV_DEG;

ScreenSats& ScreenSats::getInstance() {
    static ScreenSats instance;
    return instance;
}

float ScreenSats::floorDeg() const {
    return ZOOM_ELEV[zoom_idx];
}

void ScreenSats::setZoomIndex(int idx) {
    if (idx < 0) idx = 0;
    if (idx >= SKY_ZOOM_COUNT) idx = SKY_ZOOM_COUNT - 1;
    zoom_idx = idx;
    if (sky) SkyView_SetScale(sky, floorDeg(), "deg");
}

void ScreenSats::build() {
    zoom_idx = SKY_ZOOM_DEFAULT;

    screen = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(screen, COL_SURFACE, 0);
    lv_obj_clear_flag(screen, LV_OBJ_FLAG_SCROLLABLE);

    sky = SkyView_Create(screen, SKYVIEW_POLAR);
    SkyView_SetScale(sky, floorDeg(), "deg");
    ScreenManager::getInstance().attachGestures(sky);

    detail.create(screen);

    // Title, kept small and out of the disc's way.
    lv_obj_t *title = lv_label_create(screen);
    lv_label_set_text(title, "SATELLITES");
    lv_obj_set_style_text_font(title, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(title, COL_INK_MUTED, 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 8);
    ScreenManager::getInstance().attachPanelResetTap(title);

    lbl_zoom = lv_label_create(screen);
    lv_obj_set_style_text_font(lbl_zoom, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(lbl_zoom, COL_INK_MUTED, 0);
    lv_obj_align(lbl_zoom, LV_ALIGN_TOP_MID, 0, 26);

    /* Legend. Required because there is more than one series, and it is
     * what keeps identity from resting on colour alone - each entry
     * shows the group's actual mark shape next to its name. Built from
     * real LVGL objects rather than drawn, so it costs nothing per
     * frame (it only changes when categories change). */
    legend = lv_obj_create(screen);
    lv_obj_remove_style_all(legend);
    // Round panel: at y=425 the visible circle is only ~276 px wide, so
    // the legend has to stay inside that. Sits above LVGL's perf monitor
    // (bottom-mid), which is enabled in lv_conf.h.
    lv_obj_set_size(legend, 272, 20);
    lv_obj_align(legend, LV_ALIGN_CENTER, 0, 183);
    lv_obj_set_flex_flow(legend, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(legend, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(legend, LV_OBJ_FLAG_SCROLLABLE);

    for (int g = 0; g < SATGRP_COUNT; g++) {
        lv_obj_t *row = lv_obj_create(legend);
        lv_obj_remove_style_all(row);
        lv_obj_set_size(row, 66, 18);
        lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t *dot = lv_obj_create(row);
        lv_obj_remove_style_all(dot);
        uint8_t sz = 8;
        lv_obj_set_size(dot, sz, sz);
        lv_obj_set_style_bg_color(dot, Theme_GroupColor(g), 0);
        lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(dot,
            Theme_GroupShape(g) == MARK_SQUARE ? 1 : LV_RADIUS_CIRCLE, 0);
        lv_obj_align(dot, LV_ALIGN_LEFT_MID, 0, 0);

        lv_obj_t *txt = lv_label_create(row);
        lv_label_set_text(txt, Theme_GroupName(g));
        lv_obj_set_style_text_font(txt, &lv_font_montserrat_12, 0);
        lv_obj_set_style_text_color(txt, COL_INK_MUTED, 0);
        lv_obj_align(txt, LV_ALIGN_LEFT_MID, 12, 0);
    }
}

void ScreenSats::show() {
    if (screen == nullptr) build();
    lv_scr_load(screen);
}

void ScreenSats::handleTap(lv_coord_t x, lv_coord_t y) {
    // Nearest blip within a finger-forgiving radius - see the longer
    // explanation in screen_planes.cpp.
    int   best   = -1;
    float best_d = (float)BLIP_HIT_RADIUS_PX * BLIP_HIT_RADIUS_PX;

    for (uint16_t i = 0; i < s_blip_count; i++) {
        float dx = (float)x - s_blips[i].x;
        float dy = (float)y - s_blips[i].y;
        float d2 = dx * dx + dy * dy;
        if (d2 < best_d) { best_d = d2; best = i; }
    }

    if (best >= 0) {
        sel_norad     = s_blip_norad[best];
        has_selection = true;
        detail.show();
    } else {
        has_selection = false;
        sel_norad     = 0;
        detail.hide();
    }
    last_update_ms = 0;
}

/* ---- category filter overlay ------------------------------------ */

static void filterDoneCb(lv_event_t *e);
static void filterItemCb(lv_event_t *e);

void ScreenSats::openCategoryFilter() {
    if (filter_overlay) {        // already open - close it
        lv_obj_del(filter_overlay);
        filter_overlay = nullptr;
        return;
    }

    detail.hide();
    has_selection = false;

    filter_overlay = lv_obj_create(screen);
    lv_obj_set_size(filter_overlay, SCR_W, SCR_H);
    lv_obj_center(filter_overlay);
    lv_obj_set_style_bg_color(filter_overlay, lv_color_hex(0x05070D), 0);
    lv_obj_set_style_bg_opa(filter_overlay, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(filter_overlay, 0, 0);
    lv_obj_set_style_pad_all(filter_overlay, 0, 0);
    lv_obj_set_style_radius(filter_overlay, 0, 0);
    lv_obj_clear_flag(filter_overlay, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_move_foreground(filter_overlay);

    lv_obj_t *title = lv_label_create(filter_overlay);
    lv_label_set_text(title, "CATEGORIES");
    lv_obj_set_style_text_font(title, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(title, COL_INK, 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 44);

    // The cost model is worth stating: each enabled category is one API
    // call per rotation against a 100/hour budget, so fewer categories
    // genuinely means fresher data.
    lv_obj_t *hint = lv_label_create(filter_overlay);
    lv_obj_set_style_text_font(hint, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(hint, COL_INK_MUTED, 0);
    lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(hint, "fewer categories = faster refresh");
    lv_obj_align(hint, LV_ALIGN_TOP_MID, 0, 68);

    // Scrollable list. It must consume its own vertical drags, otherwise
    // scrolling here would zoom the sky behind it.
    lv_obj_t *list = lv_obj_create(filter_overlay);
    lv_obj_set_size(list, 320, 270);
    lv_obj_align(list, LV_ALIGN_CENTER, 0, 6);
    lv_obj_set_style_bg_opa(list, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(list, 0, 0);
    lv_obj_set_style_pad_all(list, 0, 0);
    lv_obj_set_style_pad_row(list, 4, 0);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_AUTO);

    uint32_t mask = NetTask_CategoryMask();

    for (int i = 0; i < SAT_CATEGORY_COUNT; i++) {
        lv_obj_t *cb = lv_checkbox_create(list);
        lv_checkbox_set_text(cb, SAT_CATEGORIES[i].name);
        lv_obj_set_style_text_font(cb, &lv_font_montserrat_16, 0);
        lv_obj_set_style_text_color(cb, COL_INK_DIM, 0);
        if (mask & (1UL << i)) lv_obj_add_state(cb, LV_STATE_CHECKED);
        lv_obj_add_event_cb(cb, filterItemCb, LV_EVENT_VALUE_CHANGED,
                            (void *)(intptr_t)i);
    }

    lv_obj_t *done = lv_btn_create(filter_overlay);
    lv_obj_set_size(done, 150, 42);
    lv_obj_align(done, LV_ALIGN_BOTTOM_MID, 0, -34);
    lv_obj_set_style_bg_color(done, lv_color_hex(0x1B3A52), 0);
    lv_obj_set_style_radius(done, 21, 0);
    lv_obj_add_event_cb(done, filterDoneCb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *dl = lv_label_create(done);
    lv_label_set_text(dl, "DONE");
    lv_obj_set_style_text_font(dl, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(dl, COL_INK, 0);
    lv_obj_center(dl);
}

static void filterItemCb(lv_event_t *e) {
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    lv_obj_t *cb = lv_event_get_target(e);

    uint32_t mask = NetTask_CategoryMask();
    if (lv_obj_has_state(cb, LV_STATE_CHECKED)) mask |=  (1UL << idx);
    else                                        mask &= ~(1UL << idx);

    // Never let the user switch everything off - an empty sky with no
    // explanation looks like a failure.
    if (mask == 0) {
        mask |= (1UL << idx);
        lv_obj_add_state(cb, LV_STATE_CHECKED);
    }
    NetTask_SetCategoryMask(mask);   // also requests an immediate refetch
}

static void filterDoneCb(lv_event_t *e) {
    ScreenSats::getInstance().openCategoryFilter();   // toggles it closed
}

void ScreenSats::update() {
    if (screen == nullptr) return;

    uint32_t now = millis();
    if (now - last_update_ms < UI_REFRESH_MS) return;
    last_update_ms = now;

    const float floor_deg = floorDeg();

    /* Take the snapshot lock only for this recompute pass. Never call an
     * lv_* function while holding it. */
    const SatSnapshot *s = Store_LockSats();

    uint16_t total_above = 0;
    bool     found_selected = false;
    s_blip_count = 0;

    // Highest-elevation objects first, so if we hit SAT_MAX_DRAWN the
    // ones we drop are the ones nearest the horizon. Selection sort on
    // the top N only - cheaper than sorting hundreds of entries.
    static uint16_t order[SAT_MAX_DRAWN];
    uint16_t picked = 0;

    // Filter by the enabled mask at render time as well as pruning the
    // store. The prune happens on net_task's next tick, so this is what
    // makes unticking a category disappear INSTANTLY rather than a
    // second later.
    uint32_t cat_mask = NetTask_CategoryMask();

    for (uint16_t i = 0; i < s->count; i++) {
        uint8_t ci = s->sat[i].cat_index;
        if (ci < SAT_CATEGORY_COUNT && !(cat_mask & (1UL << ci))) continue;
        if (s->sat[i].el_deg < floor_deg) continue;
        total_above++;

        float el = s->sat[i].el_deg;
        int pos = picked;
        while (pos > 0 && s->sat[order[pos - 1]].el_deg < el) pos--;
        if (pos >= SAT_MAX_DRAWN) continue;

        for (int k = (picked < SAT_MAX_DRAWN ? picked : SAT_MAX_DRAWN - 1); k > pos; k--)
            order[k] = order[k - 1];
        order[pos] = i;
        if (picked < SAT_MAX_DRAWN) picked++;
    }

    int labels_used = 0;
    for (uint16_t k = 0; k < picked; k++) {
        const Satellite *sat = &s->sat[order[k]];

        SkyPos p;
        p.az_deg  = sat->az_deg;
        p.el_deg  = sat->el_deg;
        p.range_m = sat->range_m;
        p.east_m = p.north_m = p.up_m = 0.0f;

        float x, y;
        if (!SkyMath_ToPolarXY(&p, floor_deg, SKY_CX, SKY_CY, SKY_R_PX, &x, &y))
            continue;

        uint8_t grp = Theme_CategoryGroup(sat->cat_index);

        Blip *b = &s_blips[s_blip_count];
        b->x        = x;
        b->y        = y;
        b->color    = Theme_GroupColor(grp);
        b->shape    = Theme_GroupShape(grp);
        b->size     = Theme_GroupSize(grp);
        b->opa      = LV_OPA_COVER;   // satellites rotate on their own schedule
        b->rot_deg  = 0.0f;
        b->halo     = (grp == SATGRP_VISIBLE);
        b->selected = has_selection && (sat->norad_id == sel_norad);
        b->label    = nullptr;

        s_blip_norad[s_blip_count] = sat->norad_id;

        if (b->selected) {
            char v[32];
            detail.setTitle(sat->name, Store_CategoryName(sat->cat_index),
                            Theme_GroupColor(grp));
            detail.beginRows();

            snprintf(v, sizeof(v), "%lu", (unsigned long)sat->norad_id);
            detail.addRow("NORAD ID", v);

            snprintf(v, sizeof(v), "%.1f\xC2\xB0", sat->el_deg);
            detail.addRow("ELEVATION", v);

            snprintf(v, sizeof(v), "%.1f\xC2\xB0", sat->az_deg);
            detail.addRow("AZIMUTH", v);

            snprintf(v, sizeof(v), "%.0f km", sat->alt_km);
            detail.addRow("ALTITUDE", v);

            snprintf(v, sizeof(v), "%.0f km", sat->range_m / 1000.0f);
            detail.addRow("RANGE", v);

            // A geostationary satellite sits at ~35,800 km and does not
            // move relative to the observer - worth calling out, since
            // several sit near the zenith at this latitude.
            detail.addRow("ORBIT",
                          sat->alt_km > 30000.0f ? "geostationary" :
                          sat->alt_km > 10000.0f ? "medium (MEO)"  : "low (LEO)");
            detail.endRows();
            found_selected = true;
        }

        // Label only the naked-eye-visible ones plus the very highest -
        // labelling 80 blips would be noise and would dominate frame
        // time. This is the "selective direct labels" rule.
        bool worth_labelling = (grp == SATGRP_VISIBLE) || (k < 3);
        if (worth_labelling && labels_used < 8) {
            snprintf(s_labels[labels_used], sizeof(s_labels[0]), "%s", sat->name);
            b->label = s_labels[labels_used];
            labels_used++;
        }

        s_blip_count++;
    }

    uint32_t age_ms  = (s->fetch_ms == 0) ? UINT32_MAX : (now - s->fetch_ms);
    bool     have    = s->count > 0;
    Store_UnlockSats();

    // A selected satellite can drop below the display floor, or its
    // category can be switched off. Say so instead of vanishing.
    if (has_selection && !found_selected) {
        detail.setTitle("satellite", "below horizon or filtered out", COL_STATUS_WARN);
        detail.beginRows();
        detail.endRows();
    }

    /* ---- from here on, no lock held ---- */

    SkyView_SetBlips(sky, s_blips, s_blip_count);

    // lv_label_set_text_fmt invalidates the label every time it is called,
    // even with identical text - so only call it when the text differs.
    {
        static char prev_zoom[24] = "";
        char txt[24];
        snprintf(txt, sizeof(txt), "above %.0f°", floor_deg);
        if (strcmp(txt, prev_zoom) != 0) {
            lv_label_set_text(lbl_zoom, txt);
            snprintf(prev_zoom, sizeof(prev_zoom), "%s", txt);
        }
    }

    NetStatus n = NetTask_Status();
    char       status[48];
    lv_color_t col = COL_INK_MUTED;

    if (!n.online) {
        snprintf(status, sizeof(status), LV_SYMBOL_WARNING "  connecting to wifi");
        col = COL_STATUS_WARN;
    } else if (!have) {
        snprintf(status, sizeof(status), "fetching satellites...");
    } else {
        // Count down to the next category refresh, same reasoning as the
        // aircraft screen: a countdown shows the device is working.
        int32_t left = (int32_t)(n.sat_next_ms - now);
        if (left < 0) left = 0;
        unsigned secs = (unsigned)((left + 999) / 1000);

        int hidden = (int)total_above - (int)s_blip_count;
        if (hidden > 0)
            snprintf(status, sizeof(status), "%u shown  +%d more   next %us",
                     s_blip_count, hidden, secs);
        else
            snprintf(status, sizeof(status), "%u satellites   next %us",
                     s_blip_count, secs);

        // Staleness: with categories rotating, a whole cycle is normal,
        // so only complain well past that.
        if (age_ms != UINT32_MAX && age_ms > SAT_STALE_MS) col = COL_STATUS_WARN;
    }
    SkyView_SetStatus(sky, status, col);

    // Only actually redraw when the frame differs. Between fetches the sky
    // is static, so this drops the full-disc repaint from a constant 10 Hz
    // to near zero and keeps the PSRAM bus free for the panel's scanout.
    SkyView_InvalidateIfChanged(sky);
}
