/******************************************************************
 *  Sky Radar - flight route lookup
 *  File: src/net/route_client.cpp
 ******************************************************************/

#include "route_client.h"
#include "http_json.h"
#include "net_task.h"
#include "../config/config.h"

#include <Arduino.h>
#include <string.h>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#define ROUTE_CACHE_SIZE 16
#define ADSBDB_HOST      "api.adsbdb.com"

/*  Cache lifetimes.
 *
 *  A resolved route is effectively static - flight IGO1425 flies the same
 *  city pair every day - so it is held for hours. A 404 is held only
 *  briefly, because the community database does gain entries and we do
 *  not want one miss to mean "never again".
 *
 *  A PENDING entry must time out. Route_Request keeps a single pending
 *  slot (only one aircraft can be selected at a time, so the newest
 *  request is the one that matters), which means a rapid second tap
 *  discards the first request. Without this timeout that first entry
 *  would stay PENDING forever and could never be retried.
 *
 *  All comparisons use unsigned millis() differences, which stay correct
 *  across the ~49 day wrap as long as the interval is far shorter.
 */
#define ROUTE_TTL_OK_MS       (12UL * 60UL * 60UL * 1000UL)   // 12 hours
#define ROUTE_TTL_NONE_MS     (30UL * 60UL * 1000UL)          // 30 minutes
#define ROUTE_PENDING_TTL_MS  (20UL * 1000UL)                 // 20 seconds

struct RouteEntry {
    char      callsign[9];
    RouteInfo info;
    uint32_t  used_ms;      // last read - drives least-recently-used eviction
    uint32_t  stamp_ms;     // when `info.state` was set - drives expiry
};

// True if this entry has outlived its usefulness and should be re-fetched.
static bool entryExpired(const RouteEntry *e) {
    uint32_t age = millis() - e->stamp_ms;
    switch (e->info.state) {
        case ROUTE_OK:      return age > ROUTE_TTL_OK_MS;
        case ROUTE_NONE:    return age > ROUTE_TTL_NONE_MS;
        case ROUTE_PENDING: return age > ROUTE_PENDING_TTL_MS;  // request lost
        default:            return true;
    }
}

static RouteEntry       *cache      = nullptr;
static SemaphoreHandle_t route_mtx  = nullptr;

// Single-slot request queue. One selection at a time is all the UI can
// show, so a deeper queue would only add staleness.
static char              pending[9] = "";

bool Route_Init(void) {
    cache = (RouteEntry *)heap_caps_calloc(ROUTE_CACHE_SIZE, sizeof(RouteEntry),
                                           MALLOC_CAP_SPIRAM);
    if (!cache) { Serial.println("[route] cache alloc failed"); return false; }

    route_mtx = xSemaphoreCreateMutex();
    if (!route_mtx) { Serial.println("[route] mutex create failed"); return false; }

    Serial.printf("[route] cache %u entries (%u B) in PSRAM\n",
                  (unsigned)ROUTE_CACHE_SIZE,
                  (unsigned)(ROUTE_CACHE_SIZE * sizeof(RouteEntry)));
    return true;
}

/*  LVGL's built-in Montserrat fonts are ASCII only. A municipality like
 *  "Male" comes back as "Malé", and the accented byte renders as a blank
 *  gap. Drop anything outside printable ASCII rather than show holes.
 */
static void copyAscii(char *dst, size_t cap, const char *src) {
    size_t w = 0;
    if (!src) { dst[0] = '\0'; return; }
    for (size_t i = 0; src[i] && w < cap - 1; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c >= 0x20 && c < 0x7F) dst[w++] = (char)c;
    }
    dst[w] = '\0';
}

static int findSlot(const char *callsign) {
    for (int i = 0; i < ROUTE_CACHE_SIZE; i++)
        if (cache[i].callsign[0] && strcmp(cache[i].callsign, callsign) == 0)
            return i;
    return -1;
}

static int claimSlot(const char *callsign) {
    int idx = findSlot(callsign);
    if (idx >= 0) return idx;

    // Prefer an empty slot, else evict the least recently used.
    int best = 0;
    uint32_t oldest = UINT32_MAX;
    for (int i = 0; i < ROUTE_CACHE_SIZE; i++) {
        if (!cache[i].callsign[0]) { best = i; break; }
        if (cache[i].used_ms < oldest) { oldest = cache[i].used_ms; best = i; }
    }
    memset(&cache[best], 0, sizeof(RouteEntry));
    snprintf(cache[best].callsign, sizeof(cache[best].callsign), "%s", callsign);
    return best;
}

void Route_Request(const char *callsign) {
    if (!cache || !callsign || !callsign[0]) return;

    xSemaphoreTake(route_mtx, portMAX_DELAY);

    int idx = findSlot(callsign);
    if (idx >= 0 && cache[idx].info.state != ROUTE_UNKNOWN &&
        !entryExpired(&cache[idx])) {
        // Already known and still fresh, or a request is genuinely in
        // flight. This is what makes re-tapping the same aircraft free.
        cache[idx].used_ms = millis();
        xSemaphoreGive(route_mtx);
        return;
    }

    idx = claimSlot(callsign);
    cache[idx].info.state = ROUTE_PENDING;
    cache[idx].used_ms    = millis();
    cache[idx].stamp_ms   = millis();
    snprintf(pending, sizeof(pending), "%s", callsign);

    xSemaphoreGive(route_mtx);

    // Wake net_task now rather than waiting up to a second for its next
    // tick - this lookup is user-initiated, so the latency is felt.
    NetTask_RequestRefresh();
}

bool Route_Lookup(const char *callsign, RouteInfo *out) {
    if (!cache || !callsign || !callsign[0] || !out) return false;

    xSemaphoreTake(route_mtx, portMAX_DELAY);
    int idx = findSlot(callsign);
    if (idx < 0) { xSemaphoreGive(route_mtx); return false; }

    // An expired entry - including a PENDING request that never came back -
    // reads as UNKNOWN so the caller re-requests instead of staring at a
    // stale answer or a permanent "looking up...".
    if (entryExpired(&cache[idx])) {
        cache[idx].info.state = ROUTE_UNKNOWN;
    }

    *out = cache[idx].info;
    cache[idx].used_ms = millis();
    xSemaphoreGive(route_mtx);
    return true;
}

void Route_ServicePending(void) {
    if (!cache) return;

    char callsign[9];
    xSemaphoreTake(route_mtx, portMAX_DELAY);
    snprintf(callsign, sizeof(callsign), "%s", pending);
    pending[0] = '\0';
    xSemaphoreGive(route_mtx);

    if (!callsign[0]) return;

    char url[96];
    snprintf(url, sizeof(url), "https://%s/v0/callsign/%s", ADSBDB_HOST, callsign);

    HttpResult h = HttpJson_Get(url);

    RouteInfo info = {};

    if (h.status == 404) {
        // A real answer: this callsign is not in the database. Cacheable,
        // but only briefly - the database does gain entries.
        info.state = ROUTE_NONE;
        Serial.printf("[route] %s not in database\n", callsign);
    } else if (h.status != 200) {
        /*  Transport failure - timeout, TLS problem, DNS, 5xx.
         *
         *  This must NOT be cached as "no route". Doing so meant a single
         *  dropped connection marked that callsign unknown for as long as
         *  it stayed in the cache, with no way to retry. Leave it UNKNOWN
         *  so the next tap tries again.
         */
        info.state = ROUTE_UNKNOWN;
        Serial.printf("[route] %s transport error %d - will retry\n",
                      callsign, h.status);
    } else {
        JsonDocument filter;
        JsonObject fr = filter["response"]["flightroute"].to<JsonObject>();
        fr["airline"]["name"]                = true;
        fr["origin"]["iata_code"]            = true;
        fr["origin"]["municipality"]         = true;
        fr["origin"]["latitude"]             = true;
        fr["origin"]["longitude"]            = true;
        fr["destination"]["iata_code"]       = true;
        fr["destination"]["municipality"]    = true;
        fr["destination"]["latitude"]        = true;
        fr["destination"]["longitude"]       = true;

        if (HttpJson_Parse(filter)) {
            JsonObject r = HttpJson_Doc()["response"]["flightroute"];
            if (!r.isNull()) {
                copyAscii(info.airline,   sizeof(info.airline),   r["airline"]["name"] | "");
                copyAscii(info.from_iata, sizeof(info.from_iata), r["origin"]["iata_code"] | "");
                copyAscii(info.from_city, sizeof(info.from_city), r["origin"]["municipality"] | "");
                copyAscii(info.to_iata,   sizeof(info.to_iata),   r["destination"]["iata_code"] | "");
                copyAscii(info.to_city,   sizeof(info.to_city),   r["destination"]["municipality"] | "");

                info.from_lat = r["origin"]["latitude"]       | 0.0f;
                info.from_lon = r["origin"]["longitude"]      | 0.0f;
                info.to_lat   = r["destination"]["latitude"]  | 0.0f;
                info.to_lon   = r["destination"]["longitude"] | 0.0f;

                // Coordinates are what the path line needs; without them
                // the entry is only good for text.
                bool have_coords = (info.from_lat != 0.0f || info.from_lon != 0.0f) &&
                                   (info.to_lat   != 0.0f || info.to_lon   != 0.0f);
                info.state = ROUTE_OK;

                Serial.printf("[route] %s  %s  %s -> %s%s\n",
                              callsign, info.airline,
                              info.from_iata, info.to_iata,
                              have_coords ? "" : "  (no coords)");
            } else {
                info.state = ROUTE_NONE;
            }
        } else {
            info.state = ROUTE_NONE;
        }
        // Hand the document's internal RAM back before the next handshake.
        HttpJson_Release();
    }

    xSemaphoreTake(route_mtx, portMAX_DELAY);
    int idx = claimSlot(callsign);
    cache[idx].info     = info;
    cache[idx].used_ms  = millis();
    cache[idx].stamp_ms = millis();
    xSemaphoreGive(route_mtx);
}
