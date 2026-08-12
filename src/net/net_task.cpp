/******************************************************************
 *  Sky Radar - network task
 *  File: src/net/net_task.cpp
 *
 *  Fetches ONE satellite category per wake-up, rotating through the
 *  enabled set. Each request is only a few KB, so a weak link costs us
 *  one small retry rather than restarting a 272 KB transfer, and the
 *  API budget stays predictable at one call per SAT_CALL_SPACING_MS.
 ******************************************************************/

#include "net_task.h"
#include "wifi_manager.h"
#include "http_json.h"
#include "n2yo_client.h"
#include "adsb_client.h"
#include "route_client.h"
#include "../config/config.h"
#include "../core/mem_report.h"
#include "../core/tracked_objects.h"

#include <Arduino.h>
#include <esp_heap_caps.h>

static TaskHandle_t net_handle   = nullptr;
static NetStatus    status       = {};
static uint32_t     backoff_ms   = NET_BACKOFF_MIN_MS;
static uint32_t     enabled_mask = 0;
static int          rotate_pos   = 0;

// The two feeds run on independent schedules: aircraft are cheap and
// unmetered (adsb.lol, 1 req/s allowed), satellites are rate-limited to
// 100 calls/hour, so they cannot share one cycle.
static uint32_t     last_ac_ms   = 0;
static uint32_t     last_sat_ms  = 0;

// Next enabled category, wrapping. Returns -1 if none are enabled.
static int nextCategory(void) {
    for (int i = 0; i < SAT_CATEGORY_COUNT; i++) {
        int idx = (rotate_pos + i) % SAT_CATEGORY_COUNT;
        if (enabled_mask & (1UL << idx)) {
            rotate_pos = (idx + 1) % SAT_CATEGORY_COUNT;
            return idx;
        }
    }
    return -1;
}

static int enabledCount(void) {
    int n = 0;
    for (int i = 0; i < SAT_CATEGORY_COUNT; i++)
        if (enabled_mask & (1UL << i)) n++;
    return n;
}

static void logResult(const N2yoResult &r) {
    Serial.printf("[n2yo] %-14s %2u sats  %5u B  %4u ms  (api %u/%d)",
                  Store_CategoryName(r.cat_index), r.stored,
                  (unsigned)r.bytes, (unsigned)r.total_ms,
                  r.transactions, N2YO_HOURLY_LIMIT);
    if (r.rejected_alt) Serial.printf("  [%u bad alt]", r.rejected_alt);
    Serial.println();
}

static void logSky(void) {
    const SatSnapshot *s = Store_LockSats();

    Serial.printf("  sky now: %u objects |", s->count);
    for (int c = 0; c < SAT_CATEGORY_COUNT; c++)
        if (s->per_category[c])
            Serial.printf(" %s:%u", Store_CategoryName(c), s->per_category[c]);
    Serial.println();

    // Top few by elevation - the end-to-end sanity check that
    // fetch -> parse -> project all worked. Read-only: build a small
    // top-N list rather than mutating the snapshot the UI renders.
    const int TOP_N = 5;
    int top[TOP_N];
    int found = 0;
    for (uint16_t i = 0; i < s->count; i++) {
        float el = s->sat[i].el_deg;
        int pos = found;
        while (pos > 0 && s->sat[top[pos - 1]].el_deg < el) pos--;
        if (pos >= TOP_N) continue;
        for (int k = (found < TOP_N ? found : TOP_N - 1); k > pos; k--) top[k] = top[k - 1];
        top[pos] = i;
        if (found < TOP_N) found++;
    }
    for (int k = 0; k < found; k++) {
        const Satellite *b = &s->sat[top[k]];
        Serial.printf("    %-22s el %5.1f  az %5.1f  %6.0f km  %s\n",
                      b->name, b->el_deg, b->az_deg, b->alt_km,
                      Store_CategoryName(b->cat_index));
    }
    Store_UnlockSats();
}

static void net_task(void *arg) {
    if (!HttpJson_Init(RECV_BUFFER_BYTES)) {
        Serial.println("[net] init failed - task exiting");
        vTaskDelete(nullptr);
        return;
    }

    Route_Init();

    enabled_mask = SatCategories_DefaultMask();

    Serial.printf("[net] %d categories enabled, one call per %u s "
                  "-> each refreshes every %u s\n",
                  enabledCount(), (unsigned)(SAT_CALL_SPACING_MS / 1000),
                  (unsigned)(enabledCount() * SAT_CALL_SPACING_MS / 1000));

    WiFiMgr_Init();

    for (;;) {
        if (!WiFiMgr_Ensure()) {
            status.online = false;
            Serial.printf("[net] offline, retry in %u s\n",
                          (unsigned)(backoff_ms / 1000));
            vTaskDelay(pdMS_TO_TICKS(backoff_ms));
            backoff_ms = min<uint32_t>(backoff_ms * 2, NET_BACKOFF_MAX_MS);
            continue;
        }
        status.online = true;

        uint32_t now = millis();

        /*  A category that gets unticked simply stops being fetched -
         *  merges are per-category, so nothing would ever remove its
         *  satellites and they would sit on screen forever. Prune here,
         *  on the task that owns the working set.
         */
        static uint32_t applied_mask = 0xFFFFFFFF;
        if (applied_mask != enabled_mask) {
            applied_mask = enabled_mask;
            Store_PruneToMask(enabled_mask);
        }

        /*  Route lookups next: they are user-initiated, so latency is
         *  felt directly. One small request, only when something was
         *  tapped, and only if not already cached.
         */
        Route_ServicePending();

        /* ---- aircraft: fast, cheap, unmetered ---------------------
         * adsb.lol allows 1 req/s and the payload is ~13 KB, so this
         * runs far more often than the satellite rotation. Separate
         * schedules rather than one interleaved cycle, because the two
         * feeds have completely different cost and freshness needs.  */
        if (now - last_ac_ms >= ADSB_POLL_MS) {
            last_ac_ms = now;
            status.ac_next_ms = now + ADSB_POLL_MS;
            AdsbResult a = Adsb_Fetch();

            if (a.ok) {
                status.ac_count = a.stored;
                // Name the provider: a silent regional outage is only
                // visible if you can see the chain falling through.
                Serial.printf("[adsb] %2u aircraft via %-15s %5u B  %4u ms%s\n",
                              a.stored, a.provider, (unsigned)a.bytes,
                              (unsigned)a.total_ms,
                              a.tried > 1 ? "  (failover)" : "");
            } else {
                // Every provider empty. The store still holds the previous
                // aircraft, so the display keeps flying them and fades
                // them rather than blanking.
                Serial.printf("[adsb] all %d providers returned 0 - keeping last "
                              "known aircraft (age %us)\n",
                              a.tried, (unsigned)(Store_AcAgeMs() / 1000));
            }
        }

        /* ---- satellites: one category per slot, metered ----------- */
        uint32_t spacing = SAT_CALL_SPACING_MS;
        if (status.transactions >= N2YO_BUDGET_WARN) spacing = SAT_SLOW_SPACING_MS;

        if (millis() - last_sat_ms >= spacing) {
            last_sat_ms = millis();
            status.sat_next_ms = last_sat_ms + spacing;

            int cat = nextCategory();
            if (cat >= 0) {
                N2yoResult r = N2yo_FetchCategory((uint8_t)cat);
                status.last_fetch_ok = r.ok;
                status.last_status   = r.http_status;
                if (r.transactions) status.transactions = r.transactions;

                if (r.ok) {
                    logResult(r);
                    status.sat_count     = Store_WorkingCount();
                    status.last_fetch_ms = millis();
                    backoff_ms = NET_BACKOFF_MIN_MS;

                    // Sky summary once per complete rotation. Count
                    // fetches rather than testing rotate_pos: that index
                    // wraps on the whole category TABLE, not the enabled
                    // subset, so it is rarely 0.
                    static int since_summary = 0;
                    if (++since_summary >= enabledCount()) {
                        since_summary = 0;
                        logSky();
                        Mem_ReportBrief("post-fetch");
                        Serial.printf("  net stack headroom: %u B\n",
                                      (unsigned)uxTaskGetStackHighWaterMark(nullptr));
                    }
                } else {
                    Serial.printf("[net] %s failed (http %d)\n",
                                  Store_CategoryName(cat), r.http_status);
                    // Retry this category next slot rather than skipping it.
                    rotate_pos = cat;
                }
            }
        }

        // Guard against slow fragmentation of internal RAM over days.
        if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL) < NET_HEAP_FLOOR_BYTES) {
            Serial.println("[net] internal heap below floor - restarting");
            delay(200);
            ESP.restart();
        }

        // Short tick; the two schedules above decide what actually runs.
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));
    }
}

bool NetTask_Start(void) {
    BaseType_t ok = xTaskCreatePinnedToCore(
        net_task, "net", 16384, nullptr, 2, &net_handle, 0);
    if (ok != pdPASS) {
        Serial.println("[net] FAILED to create task");
        return false;
    }
    return true;
}

void NetTask_RequestRefresh(void) {
    if (net_handle) xTaskNotifyGive(net_handle);
}

uint32_t NetTask_CategoryMask(void)          { return enabled_mask; }
void     NetTask_SetCategoryMask(uint32_t m) { enabled_mask = m; NetTask_RequestRefresh(); }

NetStatus NetTask_Status(void) { return status; }
