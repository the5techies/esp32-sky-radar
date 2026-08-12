/******************************************************************
 *  Sky Radar - N2YO satellite categories
 *  File: src/config/sat_categories.h
 *
 *  We request each category SEPARATELY rather than asking for
 *  category 0 ("everything"). Measured against the live API from this
 *  location, at search_radius 70:
 *
 *      category 0 (all)        2469 objects   272 KB
 *      10 named categories      ~130 objects    18 KB
 *
 *  That is a 93% reduction. Roughly half of the category-0 payload is
 *  orbital debris and spent rocket bodies which this display hides
 *  anyway, so it was pure waste - and on a weak link a 272 KB transfer
 *  was slow enough to trip the task watchdog.
 *
 *  Two further wins:
 *    - Categories become ACCURATE. Brightest, Amateur and Military are
 *      not detectable from a satellite's name, so the old client-side
 *      name matching simply could not identify them.
 *    - Every transfer is a few KB, so a flaky connection costs us one
 *      small retry instead of a 272 KB restart.
 *
 *  The cost: N enabled categories = N calls per refresh cycle, against
 *  a budget of 100 calls/hour. We rotate one category per
 *  SAT_CALL_SPACING_MS so the load is even and no burst ever happens.
 *
 *  Category ids come from N2YO's published table.
 ******************************************************************/

#pragma once

#include <stdint.h>

/*  Display groups.
 *
 *  20 categories cannot each get their own colour. A sky plot is a
 *  scatter - any two blips can land side by side - and validating the
 *  reference palette in that "all pairs" mode against our near-black
 *  surface shows only THREE hues stay distinguishable under
 *  colour-vision deficiency (worst pair CVD dE 9.4). A fourth hue drops
 *  the worst pair to dE 1.6, which is invisible to a deutan viewer.
 *
 *  So categories collapse into four display groups: three carrying a
 *  validated hue, plus naked-eye-visible objects in white ink. Group is
 *  ALSO encoded by blip shape, so identity never rests on colour alone.
 *  See src/ui/theme.h for the marks.
 */
typedef enum {
    SATGRP_VISIBLE = 0,   // white  + ring, always labelled: you can SEE these
    SATGRP_NAV,           // blue   + circle: GNSS, dependable, mid-orbit
    SATGRP_COMMS,         // orange + square: Starlink/OneWeb/Iridium swarms
    SATGRP_OBSERVE,       // aqua   + diamond: weather, science, imaging
    SATGRP_COUNT
} sat_group_t;

struct SatCategoryDef {
    uint8_t     n2yo_id;
    const char *name;
    bool        default_on;
    uint8_t     group;
};

static const SatCategoryDef SAT_CATEGORIES[] = {
    /* id, display name,      default, group */
    {  1, "Brightest",        true,  SATGRP_VISIBLE },
    {  2, "Space Station",    true,  SATGRP_VISIBLE },   // ISS
    { 54, "Chinese Stn",      true,  SATGRP_VISIBLE },
    { 52, "Starlink",         true,  SATGRP_COMMS   },   // biggest category, ~9 KB
    { 53, "OneWeb",           false, SATGRP_COMMS   },
    { 15, "Iridium",          false, SATGRP_COMMS   },
    { 20, "GPS",              true,  SATGRP_NAV     },
    { 22, "Galileo",          false, SATGRP_NAV     },
    { 21, "Glonass",          false, SATGRP_NAV     },
    { 35, "Beidou",           false, SATGRP_NAV     },
    { 46, "IRNSS",            false, SATGRP_NAV     },   // relevant at this longitude
    {  3, "Weather",          true,  SATGRP_OBSERVE },
    {  4, "NOAA",             false, SATGRP_OBSERVE },
    {  5, "GOES",             false, SATGRP_OBSERVE },
    { 10, "Geostationary",    false, SATGRP_OBSERVE },   // near-overhead at 9.8 N
    { 18, "Amateur Radio",    false, SATGRP_OBSERVE },
    { 26, "Science",          false, SATGRP_OBSERVE },
    { 32, "CubeSats",         false, SATGRP_OBSERVE },
    { 30, "Military",         false, SATGRP_OBSERVE },
    {  6, "Earth Resources",  false, SATGRP_OBSERVE },
};

#define SAT_CATEGORY_COUNT ((int)(sizeof(SAT_CATEGORIES) / sizeof(SAT_CATEGORIES[0])))

// Default enabled set as a bitmask over the table above.
static inline uint32_t SatCategories_DefaultMask(void) {
    uint32_t m = 0;
    for (int i = 0; i < SAT_CATEGORY_COUNT; i++)
        if (SAT_CATEGORIES[i].default_on) m |= (1UL << i);
    return m;
}
