/******************************************************************
 *  Sky Radar - N2YO satellite client
 *  File: src/net/n2yo_client.h
 *
 *  Fetches ONE category per call. See src/config/sat_categories.h for
 *  why (short version: category 0 returns 272 KB, mostly debris we
 *  never display; ten named categories total 18 KB).
 *
 *  /above/ returns geodetic subpoints only - no azimuth, no elevation -
 *  so this module also drives sky_math to derive az/el per object.
 *
 *  Called only from net_task (core 0).
 ******************************************************************/

#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

struct N2yoResult {
    bool     ok;
    int      http_status;
    uint8_t  cat_index;
    uint16_t satcount;          // as reported by the API
    uint16_t stored;            // kept after validation
    uint16_t rejected_alt;      // discarded for a corrupt altitude
    uint16_t transactions;      // API calls used in the last 60 min
    uint32_t fetch_ms;
    uint32_t total_ms;
    size_t   bytes;
};

// Fetch one category, validate, project, merge into the store and
// publish. On failure nothing is published, so the UI keeps showing the
// last good sky rather than blanking.
N2yoResult N2yo_FetchCategory(uint8_t cat_index);
