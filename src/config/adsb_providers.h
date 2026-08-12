/******************************************************************
 *  Sky Radar - ADS-B provider table
 *  File: src/config/adsb_providers.h
 *
 *  Aircraft come from community ADS-B networks, and coverage over
 *  Kerala is thin enough that any single one can go dark. Worse, they
 *  go dark INVISIBLY: adsb.lol was measured returning
 *
 *      {"ac":[], "msg":"No error", "total":0}
 *
 *  with HTTP 200, no rate-limit headers, for 12 consecutive polls -
 *  while adsb.fi reported 19 aircraft and airplanes.live 18 in the same
 *  airspace at the same instant, and adsb.lol itself returned 133
 *  aircraft over London. A regional feeder gap, not throttling. It later
 *  recovered to 22-25, so the outage is intermittent.
 *
 *  Hence a FAILOVER CHAIN rather than a single provider: try each in
 *  order and take the first response that actually contains aircraft.
 *  In the normal case that is one request.
 *
 *  Measured, 3 samples each:
 *      adsb.fi          18, 18, 18   desc 17/17   track 17/17
 *      airplanes.live   17, 17, 17   desc 16/16   track 16/16
 *      adsb.lol         22, 24, 25   desc none    track 20/24  (0 when dark)
 *
 *  adsb.fi leads because it is stable and complete. adsb.lol is kept
 *  last: it returns the most aircraft when healthy, so it is still worth
 *  having, but it must never be relied on alone. Note it supplies no
 *  `desc`, so aircraft type text disappears when it serves.
 *
 *  All three return the same ADSBexchange-v2 shape ({"ac":[...]}), so
 *  one parser handles all of them - only the URL differs.
 *
 *  TLS: adsb.fi and airplanes.live chain to GTS Root R4, adsb.lol to
 *  ISRG Root X1. Both are in CA_BUNDLE (src/net/ca_certs.h). Check the
 *  issuer before adding a provider.
 ******************************************************************/

#pragma once

struct AdsbProvider {
    const char *name;
    // printf format taking (lat, lon, radius_nm) in that order.
    const char *url_fmt;
};

static const AdsbProvider ADSB_PROVIDERS[] = {
    { "adsb.fi",        "https://opendata.adsb.fi/api/v3/lat/%.5f/lon/%.5f/dist/%d" },
    { "airplanes.live", "https://api.airplanes.live/v2/point/%.5f/%.5f/%d"          },
    { "adsb.lol",       "https://api.adsb.lol/v2/point/%.5f/%.5f/%d"                },
};

#define ADSB_PROVIDER_COUNT ((int)(sizeof(ADSB_PROVIDERS) / sizeof(ADSB_PROVIDERS[0])))
