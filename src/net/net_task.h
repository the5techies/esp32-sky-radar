/******************************************************************
 *  Sky Radar - network task
 *  File: src/net/net_task.h
 *
 *  Owns everything blocking: WiFi association, TLS handshakes, HTTP,
 *  JSON parsing. Runs on core 0 at low priority so a multi-second TLS
 *  handshake can never delay the sensor task, and cannot touch the
 *  LVGL thread on core 1 at all.
 ******************************************************************/

#pragma once

#include <stdint.h>
#include <stdbool.h>

// Creates the task. Call after Store_Init().
bool NetTask_Start(void);

// Ask for an immediate refetch (e.g. the user changed something).
// Safe to call from the LVGL thread.
void NetTask_RequestRefresh(void);

/*  Pause the sky fetches while a screen that needs low latency is showing.
 *
 *  net_task is a single task and a fetch is NOT interruptible - aircraft
 *  take ~2-3 s and an N2YO category can take far longer. So if a button
 *  press lands while one is in flight, the command simply waits, and no
 *  amount of prioritising inside the loop can change that.
 *
 *  The only way to make presses feel immediate is for there to be nothing
 *  in flight to wait for. While the Spotify screen is up, the sky feeds
 *  stand down; on the way out they resume and refetch at once.
 *
 *  Cost: satellites and aircraft go stale while you are looking at the
 *  music screen. That is invisible - you cannot see either radar from
 *  there - and both refresh within seconds of swiping back.
 *
 *  Safe to call from the LVGL thread.                                   */
void NetTask_SetSkyPaused(bool paused);

// Cheap status for the UI.
struct NetStatus {
    bool     online;
    bool     last_fetch_ok;
    uint16_t sat_count;
    uint16_t ac_count;
    uint16_t transactions;   // N2YO calls used in the last 60 min (max 100)
    uint32_t last_fetch_ms;  // satellites
    int      last_status;

    // millis() when each feed is next due. The UI counts down to these
    // rather than counting up since the last fetch - "next in 4s" tells
    // you the thing is alive and working, "12s ago" just looks stale.
    uint32_t ac_next_ms;
    uint32_t sat_next_ms;
};
NetStatus NetTask_Status(void);

// Which satellite categories to fetch, as a bitmask over
// SAT_CATEGORIES[]. Changing it triggers an immediate refetch.
// Safe to call from the LVGL thread.
uint32_t NetTask_CategoryMask(void);
void     NetTask_SetCategoryMask(uint32_t mask);
