/******************************************************************
 *  Sky Radar - flight route lookup
 *  File: src/net/route_client.h
 *
 *  ADS-B never broadcasts a route. Aircraft transmit position, velocity
 *  and callsign - nothing about where they are going. Origin and
 *  destination come from a separate database keyed on the callsign:
 *
 *      GET https://api.adsbdb.com/v0/callsign/{callsign}
 *
 *  Free, no key, ~712 bytes per response, and it returns airport
 *  COORDINATES - which is what makes a real route line possible rather
 *  than just a heading arrow. Measured 10 of 11 live callsigns resolved;
 *  an unknown one returns a clean HTTP 404.
 *
 *  TLS: Let's Encrypt, already covered by CA_BUNDLE.
 *
 *  THREADING
 *  ---------
 *  The tap that asks for a route happens on the LVGL thread, which must
 *  never block on HTTPS. So this is split:
 *
 *      UI thread   Route_Request(callsign)   - returns instantly
 *      net_task    Route_ServicePending()    - does the blocking fetch
 *      UI thread   Route_Lookup(callsign)    - reads the cache each frame
 *
 *  Results are cached by callsign, so re-tapping the same aircraft costs
 *  nothing and we stay light on a free community service.
 ******************************************************************/

#pragma once

#include <stdint.h>
#include <stdbool.h>

typedef enum {
    ROUTE_UNKNOWN = 0,   // never asked
    ROUTE_PENDING,       // fetch in flight
    ROUTE_OK,            // resolved
    ROUTE_NONE           // asked, but the database has no entry (404)
} route_state_t;

struct RouteInfo {
    route_state_t state;
    char  airline[26];
    char  from_iata[5];
    char  from_city[20];
    char  to_iata[5];
    char  to_city[20];
    float from_lat, from_lon;
    float to_lat,   to_lon;
};

bool Route_Init(void);

// UI thread: ask for a route. Non-blocking. Safe to call repeatedly.
void Route_Request(const char *callsign);

// UI thread: current knowledge for a callsign. Never blocks.
// Returns false if the callsign was never requested.
bool Route_Lookup(const char *callsign, RouteInfo *out);

// net_task only: performs at most one pending fetch per call.
void Route_ServicePending(void);
