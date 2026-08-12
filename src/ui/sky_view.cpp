/******************************************************************
 *  Sky Radar - the sky view widget
 *  File: src/ui/sky_view.cpp
 ******************************************************************/

#include "sky_view.h"
#include "theme.h"
#include "../config/config.h"

#include <Arduino.h>
#include <math.h>

// Per-widget state, hung off the object's user_data.
struct SkyViewState {
    skyview_mode_t mode;
    const Blip    *blips;
    uint16_t       count;
    float          scale_value;      // elevation floor, or range in km
    char           unit[6];
    char           status[48];
    lv_color_t     status_color;
    uint32_t       last_hash;        // frame fingerprint, for change detection
    bool           have_hash;
};

/* ---- mark drawing ---------------------------------------------- */

static void drawMark(lv_draw_ctx_t *dc, int cx, int cy, const Blip *b) {
    const int     h   = b->size / 2;
    const lv_opa_t op = b->opa ? b->opa : LV_OPA_COVER;

    if (b->halo) {
        // "Worth noticing" ring - naked-eye-visible satellites.
        lv_draw_arc_dsc_t arc;
        lv_draw_arc_dsc_init(&arc);
        arc.color = b->color;
        arc.width = 2;
        arc.opa   = (lv_opa_t)((op * LV_OPA_50) / 255);
        lv_point_t c = { (lv_coord_t)cx, (lv_coord_t)cy };
        lv_draw_arc(dc, &arc, &c, h + 5, 0, 360);
    }

    if (b->selected) {
        lv_draw_arc_dsc_t arc;
        lv_draw_arc_dsc_init(&arc);
        arc.color = COL_INK;
        arc.width = 2;
        arc.opa   = LV_OPA_COVER;
        lv_point_t c = { (lv_coord_t)cx, (lv_coord_t)cy };
        lv_draw_arc(dc, &arc, &c, h + 9, 0, 360);
    }

    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = b->color;
    d.bg_opa   = op;
    // A 2px surface-coloured ring keeps overlapping blips readable
    // instead of merging into a blob.
    d.border_color = COL_SURFACE;
    d.border_width = 2;
    d.border_opa   = op;

    if (b->shape == MARK_ARROW) {
        /* Aircraft: a filled triangle rotated to the track. Heading is
         * information a polar plot cannot express at all, and it is the
         * main reason the aircraft screen is a plan view. */
        float th = b->rot_deg * 0.01745329f;   // deg -> rad
        float s  = (float)b->size * 0.75f;
        float st = sinf(th), ct = cosf(th);

        // Nose forward along the track; two tail corners swept back.
        const float back = 2.443f;             // 140 deg in radians
        lv_point_t pts[3];
        pts[0].x = (lv_coord_t)(cx + s * st);
        pts[0].y = (lv_coord_t)(cy - s * ct);
        pts[1].x = (lv_coord_t)(cx + s * 0.72f * sinf(th + back));
        pts[1].y = (lv_coord_t)(cy - s * 0.72f * cosf(th + back));
        pts[2].x = (lv_coord_t)(cx + s * 0.72f * sinf(th - back));
        pts[2].y = (lv_coord_t)(cy - s * 0.72f * cosf(th - back));

        d.border_width = 0;
        lv_draw_triangle(dc, &d, pts);
        return;
    }

    switch (b->shape) {
        case MARK_SQUARE:  d.radius = 1; break;
        // A true rotated square is not in the low-level draw API, so the
        // diamond is approximated by a slightly rounded small square -
        // still a different silhouette from the circle at a glance.
        case MARK_DIAMOND: d.radius = 2; break;
        default:           d.radius = LV_RADIUS_CIRCLE; break;
    }

    lv_area_t a;
    a.x1 = cx - h; a.y1 = cy - h;
    a.x2 = cx + h; a.y2 = cy + h;
    lv_draw_rect(dc, &d, &a);
}

/* ---- the single draw pass -------------------------------------- */

static void skyDrawCb(lv_event_t *e) {
    if (lv_event_get_code(e) != LV_EVENT_DRAW_MAIN) return;

    lv_obj_t      *obj = lv_event_get_target(e);
    SkyViewState  *st  = (SkyViewState *)lv_obj_get_user_data(obj);
    lv_draw_ctx_t *dc  = lv_event_get_draw_ctx(e);   // v8.3 API, not v9's lv_layer_t
    if (!st) return;

    lv_area_t coords;
    lv_obj_get_coords(obj, &coords);
    const int cx = coords.x1 + SKY_CX;
    const int cy = coords.y1 + SKY_CY;

    lv_point_t centre = { (lv_coord_t)cx, (lv_coord_t)cy };

    /* range / elevation rings */
    lv_draw_arc_dsc_t arc;
    lv_draw_arc_dsc_init(&arc);
    arc.width = 1;

    for (int i = 1; i <= 4; i++) {
        int r = SKY_R_PX * i / 4;
        bool outer = (i == 4);
        arc.color = outer ? COL_RING_OUTER : COL_RING;
        arc.opa   = outer ? LV_OPA_80 : LV_OPA_40;
        arc.width = outer ? 2 : 1;
        lv_draw_arc(dc, &arc, &centre, r, 0, 360);
    }

    /* crosshair: N-S and E-W */
    lv_draw_line_dsc_t ln;
    lv_draw_line_dsc_init(&ln);
    ln.color = COL_CROSSHAIR;
    ln.width = 1;
    ln.opa   = LV_OPA_60;
    {
        lv_point_t a = { (lv_coord_t)(cx - SKY_R_PX), (lv_coord_t)cy };
        lv_point_t b = { (lv_coord_t)(cx + SKY_R_PX), (lv_coord_t)cy };
        lv_draw_line(dc, &ln, &a, &b);
        lv_point_t c = { (lv_coord_t)cx, (lv_coord_t)(cy - SKY_R_PX) };
        lv_point_t d = { (lv_coord_t)cx, (lv_coord_t)(cy + SKY_R_PX) };
        lv_draw_line(dc, &ln, &c, &d);
    }

    /* compass rose */
    lv_draw_label_dsc_t lb;
    lv_draw_label_dsc_init(&lb);
    lb.font  = &lv_font_montserrat_16;
    lb.color = COL_CARDINAL;
    lb.align = LV_TEXT_ALIGN_CENTER;

    struct { const char *t; int dx, dy; } rose[4] = {
        { "N",  0, -(SKY_R_PX + 24) },
        { "E",  (SKY_R_PX + 18), -8 },
        { "S",  0,  (SKY_R_PX + 6) },
        { "W", -(SKY_R_PX + 18), -8 },
    };
    for (int i = 0; i < 4; i++) {
        lv_area_t la;
        la.x1 = cx + rose[i].dx - 12; la.y1 = cy + rose[i].dy;
        la.x2 = la.x1 + 24;           la.y2 = la.y1 + 20;
        lv_draw_label(dc, &lb, &la, rose[i].t, NULL);
    }

    /* ring scale annotation, placed along the NE diagonal so it does
     * not collide with the crosshair or the cardinal letters */
    lb.font  = &lv_font_montserrat_12;
    lb.color = COL_INK_MUTED;
    for (int i = 1; i <= 4; i++) {
        int   r = SKY_R_PX * i / 4;
        char  txt[12];
        if (st->mode == SKYVIEW_POLAR) {
            // r = R*(90-el)/(90-floor)  ->  el = 90 - (r/R)*(90-floor)
            float el = 90.0f - ((float)r / SKY_R_PX) * (90.0f - st->scale_value);
            snprintf(txt, sizeof(txt), "%.0f", el);
        } else {
            float km = st->scale_value * (float)i / 4.0f;
            snprintf(txt, sizeof(txt), "%.0f", km);
        }
        int lx = cx + (int)(r * 0.7071f);
        int ly = cy - (int)(r * 0.7071f);
        lv_area_t la;
        la.x1 = lx - 14; la.y1 = ly - 8;
        la.x2 = lx + 14; la.y2 = ly + 8;
        lv_draw_label(dc, &lb, &la, txt, NULL);
    }

    /* blips */
    if (st->blips) {
        for (uint16_t i = 0; i < st->count; i++) {
            const Blip *b = &st->blips[i];
            drawMark(dc, coords.x1 + (int)b->x, coords.y1 + (int)b->y, b);
        }

        // Labels in a second pass so a blip never covers a label.
        lb.font  = &lv_font_montserrat_12;
        lb.color = COL_INK_DIM;
        lb.align = LV_TEXT_ALIGN_LEFT;
        for (uint16_t i = 0; i < st->count; i++) {
            const Blip *b = &st->blips[i];
            if (!b->label) continue;

            // Flip the label to the left near the right edge so it does
            // not run off the round glass.
            int off = b->size / 2 + 6;
            bool right_edge = (b->x > SKY_CX + 90);
            lv_area_t la;
            if (right_edge) {
                lb.align = LV_TEXT_ALIGN_RIGHT;
                la.x2 = coords.x1 + (int)b->x - off;
                la.x1 = la.x2 - 130;
            } else {
                lb.align = LV_TEXT_ALIGN_LEFT;
                la.x1 = coords.x1 + (int)b->x + off;
                la.x2 = la.x1 + 130;
            }
            la.y1 = coords.y1 + (int)b->y - 7;
            la.y2 = la.y1 + 16;
            lv_draw_label(dc, &lb, &la, b->label, NULL);
        }
    }

    /* Status line, placed INSIDE the disc.
     *
     * This is a round panel: only the inscribed circle is visible. At
     * cy + SKY_R_PX + 26 the text would sit at y=476, past the bottom
     * edge and well outside the glass. At cy + 150 the circle is still
     * ~374 px wide, so a centred line fits comfortably. */
    if (st->status[0]) {
        lb.font  = &lv_font_montserrat_14;
        lb.color = st->status_color;
        lb.align = LV_TEXT_ALIGN_CENTER;
        lv_area_t la;
        la.x1 = cx - 160; la.y1 = cy + 150;
        la.x2 = cx + 160; la.y2 = la.y1 + 18;
        lv_draw_label(dc, &lb, &la, st->status, NULL);
    }
}

static void skyDeleteCb(lv_event_t *e) {
    lv_obj_t *obj = lv_event_get_target(e);
    SkyViewState *st = (SkyViewState *)lv_obj_get_user_data(obj);
    if (st) { lv_mem_free(st); lv_obj_set_user_data(obj, NULL); }
}

/* ---- public ----------------------------------------------------- */

lv_obj_t *SkyView_Create(lv_obj_t *parent, skyview_mode_t mode) {
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_set_size(obj, SCR_W, SCR_H);
    lv_obj_center(obj);

    lv_obj_set_style_bg_color(obj, COL_SURFACE, 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(obj, 0, 0);
    lv_obj_set_style_pad_all(obj, 0, 0);
    lv_obj_set_style_radius(obj, 0, 0);

    // A scrollable ancestor swallows gestures, which phase 4 needs for
    // swipe navigation. Clickable so phase 5 can hit-test taps.
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(obj, LV_OBJ_FLAG_CLICKABLE);

    SkyViewState *st = (SkyViewState *)lv_mem_alloc(sizeof(SkyViewState));
    memset(st, 0, sizeof(SkyViewState));
    st->mode         = mode;
    st->scale_value  = 30.0f;
    st->status_color = COL_INK_MUTED;
    lv_obj_set_user_data(obj, st);

    lv_obj_add_event_cb(obj, skyDrawCb, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(obj, skyDeleteCb, LV_EVENT_DELETE, NULL);
    return obj;
}

void SkyView_SetBlips(lv_obj_t *obj, const Blip *blips, uint16_t count) {
    SkyViewState *st = (SkyViewState *)lv_obj_get_user_data(obj);
    if (!st) return;
    st->blips = blips;
    st->count = count;
}

void SkyView_SetMode(lv_obj_t *obj, skyview_mode_t mode) {
    SkyViewState *st = (SkyViewState *)lv_obj_get_user_data(obj);
    if (!st || st->mode == mode) return;
    st->mode      = mode;
    st->have_hash = false;      // geometry changed: force a full redraw
    lv_obj_invalidate(obj);
}

void SkyView_SetScale(lv_obj_t *obj, float v, const char *unit) {
    SkyViewState *st = (SkyViewState *)lv_obj_get_user_data(obj);
    if (!st) return;
    st->scale_value = v;
    snprintf(st->unit, sizeof(st->unit), "%s", unit ? unit : "");
}

void SkyView_SetStatus(lv_obj_t *obj, const char *text, lv_color_t color) {
    SkyViewState *st = (SkyViewState *)lv_obj_get_user_data(obj);
    if (!st) return;
    snprintf(st->status, sizeof(st->status), "%s", text ? text : "");
    st->status_color = color;
}

void SkyView_Invalidate(lv_obj_t *obj) {
    SkyViewState *st = (SkyViewState *)lv_obj_get_user_data(obj);
    if (st) st->have_hash = false;   // force the next comparison to differ
    lv_obj_invalidate(obj);
}

/*  FNV-1a over everything that affects the rendered image. Positions are
 *  quantised to whole pixels, so sub-pixel dead-reckoning drift does not
 *  trigger a redraw that would not visibly differ.                      */
bool SkyView_InvalidateIfChanged(lv_obj_t *obj) {
    SkyViewState *st = (SkyViewState *)lv_obj_get_user_data(obj);
    if (!st) return false;

    uint32_t h = 2166136261u;
    #define MIX(byte) do { h ^= (uint32_t)(byte); h *= 16777619u; } while (0)

    MIX(st->count & 0xFF);
    MIX((st->count >> 8) & 0xFF);

    int scale_q = (int)(st->scale_value * 4.0f);
    MIX(scale_q & 0xFF);
    MIX((scale_q >> 8) & 0xFF);

    for (uint16_t i = 0; i < st->count; i++) {
        const Blip *b = &st->blips[i];
        int xi = (int)b->x, yi = (int)b->y;
        MIX(xi & 0xFF); MIX((xi >> 8) & 0xFF);
        MIX(yi & 0xFF); MIX((yi >> 8) & 0xFF);
        MIX(b->shape);
        MIX(b->size);
        MIX(b->opa);
        MIX(b->selected ? 1 : 0);
        MIX(b->halo ? 1 : 0);
        MIX(lv_color_to32(b->color) & 0xFF);
        MIX((lv_color_to32(b->color) >> 8) & 0xFF);
        // Label text itself, since it is drawn.
        if (b->label) for (const char *p = b->label; *p; p++) MIX(*p);
        else MIX(0xFF);
    }

    for (const char *p = st->status; *p; p++) MIX(*p);
    #undef MIX

    if (st->have_hash && h == st->last_hash) return false;

    st->last_hash = h;
    st->have_hash = true;
    lv_obj_invalidate(obj);
    return true;
}
