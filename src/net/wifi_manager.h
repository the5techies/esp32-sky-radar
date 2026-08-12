/******************************************************************
 *  Sky Radar - WiFi connection
 *  File: src/net/wifi_manager.h
 *
 *  Called only from net_task (core 0). The UI reads status through
 *  WiFiMgr_Status(), which is a plain enum read and safe from either
 *  core.
 ******************************************************************/

#pragma once

#include <stdint.h>
#include <stdbool.h>

typedef enum {
    WIFI_STATE_IDLE = 0,
    WIFI_STATE_CONNECTING,
    WIFI_STATE_ONLINE,
    WIFI_STATE_FAILED
} wifi_state_t;

void         WiFiMgr_Init(void);

// Blocking connect with timeout. Safe to call repeatedly; returns
// immediately if already online.
bool         WiFiMgr_Ensure(void);

wifi_state_t WiFiMgr_Status(void);
int          WiFiMgr_RSSI(void);
const char  *WiFiMgr_IP(void);

// True once NTP has given us a plausible wall clock.
bool         WiFiMgr_TimeSynced(void);
