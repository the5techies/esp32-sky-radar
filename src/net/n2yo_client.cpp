/******************************************************************
 *  Sky Radar - N2YO satellite client
 *  File: src/net/n2yo_client.cpp
 ******************************************************************/

#include "n2yo_client.h"
#include "http_json.h"
#include "../config/config.h"
#include "../core/observer.h"
#include "../core/sky_math.h"
#include "../core/tracked_objects.h"

#include <Arduino.h>
#include <string.h>

N2yoResult N2yo_FetchCategory(uint8_t cat_index) {
    N2yoResult res = {};
    res.cat_index = cat_index;

    if (cat_index >= SAT_CATEGORY_COUNT) return res;

    uint32_t    t_start = millis();
    ObserverPos o       = Observer_Get();
    uint8_t     cat_id  = SAT_CATEGORIES[cat_index].n2yo_id;

    // The literal "/&apiKey=" (slash then ampersand) is what N2YO's own
    // documentation specifies. It looks wrong; it is not.
    char url[256];
    snprintf(url, sizeof(url),
             "https://%s/rest/v1/satellite/above/%.5f/%.5f/%.0f/%d/%u/&apiKey=%s",
             N2YO_HOST, o.lat_deg, o.lon_deg, o.alt_m,
             N2YO_SEARCH_RADIUS, (unsigned)cat_id, N2YO_API_KEY);

    HttpResult h = HttpJson_Get(url);
    res.http_status = h.status;
    res.fetch_ms    = h.fetch_ms;
    res.bytes       = h.bytes;

    if (h.status != 200 || h.truncated) {
        Serial.printf("[n2yo] %-14s HTTP %d (%u B) after %u ms\n",
                      SAT_CATEGORIES[cat_index].name, h.status,
                      (unsigned)h.bytes, (unsigned)h.fetch_ms);
        return res;
    }

    // Keep only the five fields we need; drop intDesignator/launchDate.
    JsonDocument filter;
    filter["info"]["satcount"]          = true;
    filter["info"]["transactionscount"] = true;
    JsonObject fs = filter["above"].add<JsonObject>();
    fs["satid"]   = true;
    fs["satname"] = true;
    fs["satlat"]  = true;
    fs["satlng"]  = true;
    fs["satalt"]  = true;

    if (!HttpJson_Parse(filter)) return res;

    JsonDocument &doc = HttpJson_Doc();
    res.satcount     = doc["info"]["satcount"]          | 0;
    res.transactions = doc["info"]["transactionscount"] | 0;

    // An empty category is a normal, successful result: it just means
    // nothing from that group is overhead right now. Publish it so the
    // category's entries are correctly cleared.
    JsonArray above = doc["above"].as<JsonArray>();

    Store_MergeBegin(cat_index);

    uint32_t now = millis();

    if (!above.isNull()) {
        for (JsonObject s : above) {
            float alt_km = s["satalt"] | 0.0f;

            // N2YO returns corrupt altitudes for objects with broken
            // TLEs - values up to 5.8e14 km were observed. Unchecked
            // these produce absurd az/el and visible garbage.
            if (!(alt_km > SAT_ALT_MIN_KM && alt_km < SAT_ALT_MAX_KM)) {
                res.rejected_alt++;
                continue;
            }

            float lat = s["satlat"] | 0.0f;
            float lon = s["satlng"] | 0.0f;
            if (lat < -90.0f || lat > 90.0f) { res.rejected_alt++; continue; }

            Satellite sat = {};
            const char *name = s["satname"] | "?";
            strncpy(sat.name, name, sizeof(sat.name) - 1);

            sat.norad_id  = s["satid"] | 0;
            sat.lat       = lat;
            sat.lon       = lon;
            sat.alt_km    = alt_km;
            sat.rx_ms     = now;
            sat.has_rate  = false;      // phase 6 derives rates
            sat.cat_index = cat_index;

            SkyPos p;
            SkyMath_Project(lat, lon, alt_km * 1000.0, &p);
            sat.az_deg  = p.az_deg;
            sat.el_deg  = p.el_deg;
            sat.range_m = p.range_m;

            if (!Store_MergeAdd(&sat)) break;   // store full
            res.stored++;
        }
    }

    // Hand the document's internal RAM back before the next handshake.
    HttpJson_Release();

    Store_MergeCommit(cat_index);

    res.ok       = true;
    res.total_ms = millis() - t_start;
    return res;
}
