/******************************************************************
 *  Sky Radar - the object store
 *  File: src/core/tracked_objects.h
 *
 *  Cross-core handoff between net_task (core 0, producer) and the LVGL
 *  loop (core 1, consumer), using a DOUBLE BUFFER with a mutex held
 *  only for the index flip:
 *
 *    1. net_task builds into a private working set, then copies into
 *       the back buffer with NO lock held.
 *    2. It takes the mutex, flips the front index, releases. The lock
 *       is held for microseconds.
 *    3. The UI takes the mutex for one recompute pass, reads the front
 *       buffer in place (zero copies), and releases.
 *
 *  Because categories are fetched one at a time on rotation, the
 *  working set is MERGED per category: fetching "Starlink" replaces
 *  only the Starlink entries and leaves everything else untouched.
 *
 *  Everything is fixed-size POD in PSRAM - no String, no per-object
 *  heap, nothing to fragment over days of running.
 ******************************************************************/

#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "../config/config.h"

struct Satellite {
    char     name[25];
    uint32_t norad_id;

    float    lat, lon, alt_km;
    float    lat_rate, lon_rate, alt_rate;   // deg/s, deg/s, km/s
    uint32_t rx_ms;
    bool     has_rate;          // false until a second sample gives motion

    uint8_t  cat_index;         // index into SAT_CATEGORIES[]

    // Derived at fetch time; refreshed per frame once the UI runs.
    float    az_deg, el_deg, range_m;
    float    sx, sy;            // smoothed screen position
};

struct SatSnapshot {
    Satellite sat[MAX_SATELLITES];
    uint16_t  count;
    uint16_t  per_category[SAT_CATEGORY_COUNT];
    uint32_t  updated_ms[SAT_CATEGORY_COUNT];   // per-category freshness
    uint32_t  fetch_ms;                          // last publish
    bool      ok;
};

/* ---- aircraft ---------------------------------------------------- */

struct Aircraft {
    char     hex[7];            // ICAO24, the stable identity
    char     flight[9];         // callsign; may be absent
    char     type[5];           // ICAO type code e.g. "A20N"
    char     reg[8];            // registration; may be absent
    char     airline[18];       // resolved from the callsign prefix

    float    lat, lon;
    float    alt_m;
    float    gs_ms;             // ground speed
    float    track_deg;         // 0 = N, clockwise
    float    vrate_ms;          // + = climbing
    float    dst_km, dir_deg;   // straight from the API, precomputed

    uint32_t rx_ms;
    bool     on_ground;
    bool     alt_known;
    bool     track_known;

    // Derived per frame.
    float    east_m, north_m;
    float    sx, sy;
};

struct AcSnapshot {
    Aircraft ac[MAX_AIRCRAFT];
    uint16_t count;
    uint16_t reported;          // total the API said were in range
    uint32_t fetch_ms;
    bool     ok;
};

bool Store_Init(void);

/* ---- producer side (net_task only) -----------------------------
 * Merge one category's worth of results into the working set, then
 * publish. Begin/Add/Commit replaces exactly that category.          */
void Store_MergeBegin(uint8_t cat_index);
bool Store_MergeAdd(const Satellite *s);
void Store_MergeCommit(uint8_t cat_index);

/*  Drop every satellite whose category is NOT set in `keep_mask`, then
 *  publish.
 *
 *  Needed because merges are per-category: a category that stops being
 *  fetched is never touched again, so its satellites would otherwise
 *  stay on screen forever after the user unticks it. Call from net_task.
 */
void Store_PruneToMask(uint32_t keep_mask);

uint16_t Store_WorkingCount(void);

/* ---- consumer side (LVGL thread only) --------------------------
 * Always pair Lock with Unlock. Never call any lv_* function while
 * holding it, and never hold it across a frame boundary.             */
const SatSnapshot *Store_LockSats(void);
void               Store_UnlockSats(void);

// Age of the published snapshot in ms; UINT32_MAX if nothing yet.
uint32_t Store_SatAgeMs(void);

const char *Store_CategoryName(uint8_t cat_index);

/* ---- aircraft ---------------------------------------------------
 * Separate buffers and a separate mutex from the satellites, so a slow
 * satellite fetch never stalls the aircraft screen or vice versa.     */
AcSnapshot       *Store_AcBackBuffer(void);   // producer: free to write
void              Store_PublishAc(uint16_t reported);
const AcSnapshot *Store_LockAc(void);
void              Store_UnlockAc(void);
uint32_t          Store_AcAgeMs(void);

// Airline name from a callsign prefix ("IGO435" -> "IndiGo").
// Returns "" when unknown. adsb.lol omits desc/ownOp entirely, so this
// small table is what puts a human-readable operator on screen.
const char *Store_AirlineFromCallsign(const char *callsign);
