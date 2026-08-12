/******************************************************************
 *  Sky Radar - WiFi connection
 *  File: src/net/wifi_manager.cpp
 ******************************************************************/

#include "wifi_manager.h"
#include "../config/config.h"
#include "../core/mem_report.h"

#include <Arduino.h>
#include <WiFi.h>
#include <time.h>

static wifi_state_t state = WIFI_STATE_IDLE;
static char         ip_str[20] = "0.0.0.0";
static bool         time_synced = false;

void WiFiMgr_Init(void) {
    WiFi.persistent(false);          // don't wear out flash storing creds
    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(true);

    // Modem sleep costs a lot of throughput, and we have a ~280 KB
    // response to pull down. This is a mains-powered desk display, so
    // trade the power saving for a transfer that finishes.
    WiFi.setSleep(false);
    state = WIFI_STATE_IDLE;
}

static void syncTime(void) {
    // Wall clock is for the status bar only. All motion extrapolation
    // uses millis() deltas, never this - see plan risk 9.
    configTime(0, 0, "pool.ntp.org", "time.google.com");

    uint32_t start = millis();
    while (time(nullptr) < 1700000000 && millis() - start < 8000) {
        vTaskDelay(pdMS_TO_TICKS(200));
    }
    time_synced = time(nullptr) >= 1700000000;

    if (time_synced) {
        time_t  n  = time(nullptr);
        struct tm t;
        gmtime_r(&n, &t);
        Serial.printf("[wifi] time synced: %04d-%02d-%02d %02d:%02d:%02d UTC\n",
                      t.tm_year + 1900, t.tm_mon + 1, t.tm_mday,
                      t.tm_hour, t.tm_min, t.tm_sec);
    } else {
        Serial.println("[wifi] NTP sync failed (non-fatal)");
    }
}

bool WiFiMgr_Ensure(void) {
    if (WiFi.status() == WL_CONNECTED) {
        state = WIFI_STATE_ONLINE;
        return true;
    }

    state = WIFI_STATE_CONNECTING;
    Serial.printf("[wifi] connecting to \"%s\" ...\n", WIFI_SSID);

    WiFi.begin(WIFI_SSID, WIFI_PASS);

    uint32_t start = millis();
    while (WiFi.status() != WL_CONNECTED &&
           millis() - start < WIFI_CONNECT_TIMEOUT_MS) {
        vTaskDelay(pdMS_TO_TICKS(250));
    }

    if (WiFi.status() != WL_CONNECTED) {
        state = WIFI_STATE_FAILED;
        Serial.printf("[wifi] FAILED after %u ms (status %d)\n",
                      (unsigned)(millis() - start), (int)WiFi.status());
        return false;
    }

    state = WIFI_STATE_ONLINE;
    snprintf(ip_str, sizeof(ip_str), "%s", WiFi.localIP().toString().c_str());
    Serial.printf("[wifi] online: %s  rssi %d dBm  (%u ms)\n",
                  ip_str, WiFi.RSSI(), (unsigned)(millis() - start));

    // The WiFi stack is the single biggest consumer of internal RAM;
    // this is the number to watch against the phase 0 baseline.
    Mem_ReportBrief("wifi-up");

    if (!time_synced) syncTime();
    return true;
}

wifi_state_t WiFiMgr_Status(void)   { return state; }
int          WiFiMgr_RSSI(void)     { return WiFi.RSSI(); }
const char  *WiFiMgr_IP(void)       { return ip_str; }
bool         WiFiMgr_TimeSynced(void) { return time_synced; }
