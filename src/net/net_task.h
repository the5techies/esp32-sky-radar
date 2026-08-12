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
