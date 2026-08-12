/******************************************************************
 *  Sky Radar - ADS-B aircraft client
 *  File: src/net/adsb_client.cpp
 ******************************************************************/

#include "adsb_client.h"
#include "http_json.h"
#include "../config/config.h"
#include "../config/adsb_providers.h"
#include "../core/observer.h"
#include "../core/sky_math.h"
#include "../core/tracked_objects.h"

#include <Arduino.h>
#include <string.h>

#define KT_TO_MS    0.514444f
#define FT_TO_M     0.3048f
#define FPM_TO_MS   0.00508f
#define NM_TO_KM    1.852f

// Trim trailing spaces - callsigns arrive space-padded.
static void copyTrimmed(char *dst, size_t cap, const char *src) {
    if (!src) { dst[0] = '\0'; return; }
    size_t n = strlen(src);
    while (n > 0 && (src[n - 1] == ' ' || src[n - 1] == '\t')) n--;
    if (n > cap - 1) n = cap - 1;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

/*  Parse the buffered response into the store's back buffer.
 *  Does NOT publish - the caller decides that, because an empty result
 *  must leave the previous snapshot untouched.
 *  Returns the number of aircraft stored.
 */
static uint16_t parseInto(AcSnapshot *back, uint16_t *no_position) {
    // Keep ~14 of the ~49 fields each aircraft carries.
    JsonDocument filter;
    JsonObject f = filter["ac"].add<JsonObject>();
    f["hex"]       = true;
    f["flight"]    = true;
    f["r"]         = true;
    f["t"]         = true;
    f["desc"]      = true;   // adsb.fi / airplanes.live give this; adsb.lol does not
    f["lat"]       = true;
    f["lon"]       = true;
    f["alt_baro"]  = true;
    f["alt_geom"]  = true;
    f["gs"]        = true;
    f["track"]     = true;
    f["baro_rate"] = true;
    f["dst"]       = true;
    f["dir"]       = true;

    if (!HttpJson_Parse(filter)) return 0;

    JsonDocument &doc = HttpJson_Doc();
    JsonArray     arr = doc["ac"].as<JsonArray>();
    if (arr.isNull()) { HttpJson_Release(); return 0; }

    back->count = 0;
    uint32_t now = millis();

    for (JsonObject a : arr) {
        if (back->count >= MAX_AIRCRAFT) break;

        // Position is the one thing we cannot do without.
        if (!a["lat"].is<float>() || !a["lon"].is<float>()) {
            (*no_position)++;
            continue;
        }

        Aircraft ac = {};
        ac.lat = a["lat"].as<float>();
        ac.lon = a["lon"].as<float>();

        copyTrimmed(ac.hex,    sizeof(ac.hex),    a["hex"]    | "");
        copyTrimmed(ac.flight, sizeof(ac.flight), a["flight"] | "");
        copyTrimmed(ac.type,   sizeof(ac.type),   a["t"]      | "");
        copyTrimmed(ac.reg,    sizeof(ac.reg),    a["r"]      | "");

        // Prefer the provider's own description ("Boeing 737-800"); fall
        // back to the airline resolved from the callsign prefix, which is
        // all we get from adsb.lol.
        const char *desc = a["desc"] | "";
        if (desc[0]) copyTrimmed(ac.airline, sizeof(ac.airline), desc);
        else         copyTrimmed(ac.airline, sizeof(ac.airline),
                                 Store_AirlineFromCallsign(ac.flight));

        /* alt_baro is EITHER a number in feet OR the string "ground" -
         * both were observed in one response. Reading it blindly as a
         * float yields 0, which would park airborne traffic at sea level.
         * Prefer alt_geom when present. */
        ac.on_ground = false;
        ac.alt_known = false;
        if (a["alt_baro"].is<const char *>()) {
            const char *s = a["alt_baro"];
            if (s && strcmp(s, "ground") == 0) {
                ac.on_ground = true;
                ac.alt_m     = 0.0f;
                ac.alt_known = true;
            }
        } else if (a["alt_geom"].is<float>()) {
            ac.alt_m     = a["alt_geom"].as<float>() * FT_TO_M;
            ac.alt_known = true;
        } else if (a["alt_baro"].is<float>()) {
            ac.alt_m     = a["alt_baro"].as<float>() * FT_TO_M;
            ac.alt_known = true;
        }

        // gs / track / baro_rate are each absent on some aircraft.
        ac.gs_ms       = a["gs"].is<float>() ? a["gs"].as<float>() * KT_TO_MS : 0.0f;
        ac.track_known = a["track"].is<float>();
        ac.track_deg   = ac.track_known ? a["track"].as<float>() : 0.0f;
        ac.vrate_ms    = a["baro_rate"].is<float>()
                         ? a["baro_rate"].as<float>() * FPM_TO_MS : 0.0f;

        ac.dst_km  = a["dst"].is<float>() ? a["dst"].as<float>() * NM_TO_KM : 0.0f;
        ac.dir_deg = a["dir"].is<float>() ? a["dir"].as<float>() : 0.0f;

        ac.rx_ms = now;

        // ENU offsets drive the plan projection.
        SkyPos p;
        SkyMath_Project(ac.lat, ac.lon, ac.alt_m, &p);
        ac.east_m  = p.east_m;
        ac.north_m = p.north_m;

        back->ac[back->count++] = ac;
    }

    uint16_t n = back->count;
    HttpJson_Release();   // give the document's internal RAM back
    return n;
}

AdsbResult Adsb_Fetch(void) {
    AdsbResult  res     = {};
    uint32_t    t_start = millis();
    ObserverPos o       = Observer_Get();

    AcSnapshot *back = Store_AcBackBuffer();

    for (int i = 0; i < ADSB_PROVIDER_COUNT; i++) {
        const AdsbProvider *prov = &ADSB_PROVIDERS[i];
        res.tried++;

        char url[192];
        snprintf(url, sizeof(url), prov->url_fmt,
                 o.lat_deg, o.lon_deg, ADSB_FETCH_RADIUS_NM);

        HttpResult h = HttpJson_Get(url);
        res.http_status = h.status;
        res.fetch_ms   += h.fetch_ms;
        res.bytes       = h.bytes;

        if (h.status != 200 || h.truncated) {
            Serial.printf("[adsb] %-15s HTTP %d - trying next\n", prov->name, h.status);
            continue;
        }

        uint16_t n = parseInto(back, &res.no_position);
        res.reported = n;

        if (n > 0) {
            // This provider has data - publish and stop.
            Store_PublishAc(n);
            res.ok       = true;
            res.provider = prov->name;
            res.stored   = n;
            res.total_ms = millis() - t_start;
            return res;
        }

        // HTTP 200 with an empty list. Not an error, just no coverage
        // from this provider right now - fall through to the next.
        Serial.printf("[adsb] %-15s returned 0 aircraft - trying next\n", prov->name);
    }

    /*  Every provider came back empty.
     *
     *  Deliberately do NOT publish. The previous snapshot stays live and
     *  the aircraft keep flying under dead reckoning until they age out
     *  and fade. Publishing an empty set here would blank a display that
     *  was correct seconds ago - which is precisely what made a flaky
     *  feed look catastrophic.
     */
    res.ok       = false;
    res.provider = nullptr;
    res.stored   = 0;
    res.total_ms = millis() - t_start;
    return res;
}
