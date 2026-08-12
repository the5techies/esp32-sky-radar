/******************************************************************
 *  Sky Radar - ADS-B aircraft client
 *  File: src/net/adsb_client.h
 *
 *  Provider: adsb.lol (no key, no auth, 1 req/s).
 *  GET https://api.adsb.lol/v2/point/{lat}/{lon}/{radius_nm}
 *
 *  Chosen on measured coverage over this location - see config.h.
 *  Behind a thin interface because adsb.fi and airplanes.live return
 *  the same shape and may need to be swapped in.
 *
 *  Called only from net_task (core 0).
 ******************************************************************/

#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

struct AdsbResult {
    bool        ok;             // a provider answered with at least one aircraft
    int         http_status;
    const char *provider;       // which one served this fetch (NULL if none did)
    uint8_t     tried;          // how many providers we had to ask
    uint16_t    reported;       // aircraft the API returned
    uint16_t    stored;         // kept after validation
    uint16_t    no_position;    // dropped: no usable lat/lon
    uint32_t    fetch_ms;
    uint32_t    total_ms;
    size_t      bytes;
};

/*  Walks the provider chain and publishes the FIRST non-empty result.
 *
 *  If every provider returns zero aircraft, NOTHING is published - the
 *  previous snapshot stays live so the existing aircraft keep flying
 *  under dead reckoning. Publishing an empty set would wipe the display
 *  on a single hiccup from a flaky feed, which is exactly the bug this
 *  replaced.
 */
AdsbResult Adsb_Fetch(void);
