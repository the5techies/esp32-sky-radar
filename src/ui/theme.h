/******************************************************************
 *  Sky Radar - visual theme
 *  File: src/ui/theme.h
 *
 *  Colours are NOT chosen by eye. The three categorical hues were
 *  validated for colour-vision deficiency against this screen's actual
 *  surface (#05070D) in "all pairs" mode, which is the right mode for a
 *  scatter plot where any two blips can land next to each other:
 *
 *      blue / orange / aqua   worst pair CVD dE 9.4, normal dE 20.9  PASS
 *      + any 4th hue          worst pair CVD dE 1.6                  FAIL
 *
 *  Hence three hues only, with group ALSO encoded as a shape so identity
 *  never depends on colour alone, plus white ink reserved for
 *  naked-eye-visible objects (which are always direct-labelled).
 ******************************************************************/

#pragma once

#include <lvgl.h>
#include "../config/sat_categories.h"

/* ---- surfaces & ink -------------------------------------------- */
#define COL_SURFACE      lv_color_hex(0x05070D)   // near-black panel
#define COL_INK          lv_color_hex(0xFFFFFF)
#define COL_INK_DIM      lv_color_hex(0xC3C2B7)
#define COL_INK_MUTED    lv_color_hex(0x898781)
// Needs-attention ink: a state the user can fix, not an error. Kept out of
// the categorical hues below so it never reads as a data colour.
#define COL_WARN         lv_color_hex(0xE0A83A)

/* ---- radar chrome (recessive: never competes with the data) ----- */
#define COL_RING         lv_color_hex(0x1B3A52)
#define COL_RING_OUTER   lv_color_hex(0x2C5A7A)
#define COL_CROSSHAIR    lv_color_hex(0x14304A)
#define COL_CARDINAL     lv_color_hex(0x6F8FA8)

/* ---- validated categorical hues -------------------------------- */
#define COL_GRP_VISIBLE  lv_color_hex(0xFFFFFF)   // ink, not a hue
#define COL_GRP_NAV      lv_color_hex(0x3987E5)   // blue
#define COL_GRP_COMMS    lv_color_hex(0xD95926)   // orange
#define COL_GRP_OBSERVE  lv_color_hex(0x199E70)   // aqua

/* ---- status (reserved; never used for a series) ----------------- */
#define COL_STATUS_WARN  lv_color_hex(0xFAB219)
#define COL_STATUS_BAD   lv_color_hex(0xD03B3B)
#define COL_STATUS_OK    lv_color_hex(0x0CA30C)

/* ---- blip marks ------------------------------------------------- *
 * Shape is the secondary encoding that makes the 3-hue palette legal
 * for a scatter. Sizes are diameters in px.                          */
typedef enum {
    MARK_CIRCLE = 0,
    MARK_SQUARE,
    MARK_DIAMOND,
    MARK_STAR,      // visible/station: circle + contrasting ring
    MARK_ARROW      // aircraft: filled triangle rotated to its track
} mark_shape_t;

/* ---- aircraft altitude ramp ------------------------------------- *
 * Altitude is a MAGNITUDE, so this is a sequential/ordinal encoding:
 * ONE hue, monotone lightness - never a rainbow. Validated on this
 * surface: single hue (2 deg spread), monotone L, adjacent dL >= 0.06,
 * light end 4.56:1 vs surface. Brighter = higher.                    */
#define COL_ALT_LOW      lv_color_hex(0x2A78D6)   // < 3 km
#define COL_ALT_MID      lv_color_hex(0x5598E7)   // 3 - 8 km
#define COL_ALT_HIGH     lv_color_hex(0x9EC5F4)   // > 8 km
#define COL_ALT_GROUND   lv_color_hex(0x898781)   // on the ground: muted, inert

static inline lv_color_t Theme_AltColor(float alt_m, bool on_ground, bool known) {
    if (on_ground || !known) return COL_ALT_GROUND;
    if (alt_m < 3000.0f)  return COL_ALT_LOW;
    if (alt_m < 8000.0f)  return COL_ALT_MID;
    return COL_ALT_HIGH;
}

static inline lv_color_t Theme_GroupColor(uint8_t group) {
    switch (group) {
        case SATGRP_VISIBLE: return COL_GRP_VISIBLE;
        case SATGRP_NAV:     return COL_GRP_NAV;
        case SATGRP_COMMS:   return COL_GRP_COMMS;
        case SATGRP_OBSERVE: return COL_GRP_OBSERVE;
        default:             return COL_INK_MUTED;
    }
}

static inline mark_shape_t Theme_GroupShape(uint8_t group) {
    switch (group) {
        case SATGRP_VISIBLE: return MARK_STAR;
        case SATGRP_NAV:     return MARK_CIRCLE;
        case SATGRP_COMMS:   return MARK_SQUARE;
        case SATGRP_OBSERVE: return MARK_DIAMOND;
        default:             return MARK_CIRCLE;
    }
}

static inline uint8_t Theme_GroupSize(uint8_t group) {
    // Visible objects are the point of the display, so they read largest.
    // Comms swarms are smallest: there can be 60+ of them at once and
    // fat marks would turn the disc into a smear.
    switch (group) {
        case SATGRP_VISIBLE: return 13;
        case SATGRP_NAV:     return 9;
        case SATGRP_COMMS:   return 7;
        case SATGRP_OBSERVE: return 9;
        default:             return 8;
    }
}

static inline const char *Theme_GroupName(uint8_t group) {
    switch (group) {
        case SATGRP_VISIBLE: return "Visible";
        case SATGRP_NAV:     return "Nav";
        case SATGRP_COMMS:   return "Comms";
        case SATGRP_OBSERVE: return "Observe";
        default:             return "?";
    }
}

// Group for a category index (via the category table).
static inline uint8_t Theme_CategoryGroup(uint8_t cat_index) {
    if (cat_index >= SAT_CATEGORY_COUNT) return SATGRP_OBSERVE;
    return SAT_CATEGORIES[cat_index].group;
}
