/******************************************************************
 *  Sky Radar - build configuration
 *  File: src/config/config.h
 *
 *  Everything tunable lives here. Secrets live in secrets.h, which is
 *  gitignored and included at the bottom of this file.
 ******************************************************************/

#pragma once

#include <stdint.h>

/* =================================================================
 *  OBSERVER
 *  There is no GPS on this board and the device never moves, so a fixed
 *  coordinate is the single source of truth for every projection, the
 *  aircraft query radius and the satellite fetch.
 *
 *  OBS_LAT_DEG / OBS_LON_DEG / OBS_ALT_M are defined in secrets.h, which
 *  is gitignored - a precise home location is personal data, and unlike
 *  an API key it cannot be rotated once it is public.
 *
 *  Copy secrets_example.h to secrets.h and set your own position.
 * ================================================================= */

/* =================================================================
 *  STORE CAPACITY
 *  Sized to hold the FULL widest fetch, because BOTH zoom and category
 *  filtering are client-side: we fetch wide once and re-project, never
 *  refetch. That means the store must hold every category, including
 *  the debris that is hidden by default.
 *
 *  Sized to MEASURED reality, not worst case. With the 6 default
 *  categories the store holds ~90 satellites; enabling all 20 would be
 *  a few hundred. Aircraft peak at 24 within the full 463 km radius.
 *
 *  These are kept tight on purpose: every snapshot lives in PSRAM, and
 *  PSRAM bandwidth is shared with the display's 32 MB/s scanout. Smaller
 *  arrays mean smaller copies, which means shorter bursts on the bus
 *  the panel is trying to read from.
 * ================================================================= */
#define MAX_AIRCRAFT        60
#define MAX_SATELLITES      250

/* =================================================================
 *  AIRCRAFT  -  airplanes.live (no key, no auth, 1 req/s)
 *  GET https://api.airplanes.live/v2/point/{lat}/{lon}/{radius_nm}
 * ================================================================= */
/*  Provider: adsb.lol.
 *
 *  ADS-B networks are crowd-sourced and coverage over Kerala is thin.
 *  MEASURED live at this location, same instant:
 *      adsb.lol         26 aircraft   <- best
 *      adsb.fi          21
 *      airplanes.live   18
 *      OpenSky (4 deg)   9
 *
 *  And by radius, on adsb.lol:
 *       56 km:  1      185 km:  5      370 km:  9
 *      111 km:  3      278 km:  6      463 km: 24
 *
 *  So we fetch the maximum useful radius and the range rings are far
 *  larger than a dense-airspace design would use - at 100 km this
 *  screen would be empty most of the time.
 *
 *  Kept behind a thin interface: adsb.lol's docs warn a key may be
 *  required in future, and adsb.fi / airplanes.live are drop-in
 *  alternatives with the same response shape.
 */
#define ADSB_HOST            "api.adsb.lol"
#define ADSB_FETCH_RADIUS_NM 250      // 463 km, the API maximum
// 1 req/s is allowed and the feed is unmetered; the only cost is a TLS
// handshake, no longer a memory concern since LVGL direct mode returned
// 46 KB of internal RAM (128 KB free, 87 KB largest block). Fresher
// positions mean dead reckoning invents less, and a provider going dark
// is detected twice as fast.
#define ADSB_POLL_MS         10000
#define ADSB_STALE_MS        90000    // stop dead-reckoning past this age

// Plan-view zoom steps, in km. Sized for sparse coverage.
#define PLAN_ZOOM_COUNT     4
#define PLAN_ZOOM_KM        { 100.0f, 200.0f, 330.0f, 465.0f }
#define PLAN_ZOOM_DEFAULT   3         // -> 465 km, the whole fetched area

/*  The aircraft screen can also be shown as a POLAR sky view (long-press
 *  to toggle) - "where do I look up to see this plane".
 *
 *  Its elevation floor starts at 0 deg because aircraft are LOW: an
 *  airliner at 11 km sitting 50 km away is only 12 deg up. That is also
 *  why plan view remains the default - at any usable floor most traffic
 *  bunches near the rim. The sky view earns its place for the few
 *  aircraft close enough to actually spot.
 */
#define PLANE_SKY_ZOOM_COUNT    4
#define PLANE_SKY_ZOOM_ELEV_DEG { 0.0f, 5.0f, 15.0f, 30.0f }
#define PLANE_SKY_ZOOM_DEFAULT  0         // -> everything above the horizon

/* =================================================================
 *  SATELLITES  -  N2YO (free key, 100 'above' calls per hour)
 *  GET https://api.n2yo.com/rest/v1/satellite/above/
 *      {lat}/{lon}/{alt_m}/{search_radius}/{category}/&apiKey=KEY
 *
 *  search_radius is DEGREES FROM ZENITH, so it equals
 *  (90 - minimum_elevation). 70 => everything above 20 deg elevation.
 *
 *  We request one NAMED category per call and rotate through the
 *  enabled set - see src/config/sat_categories.h for why, with the
 *  measured payload numbers.
 * ================================================================= */
#define N2YO_HOST           "api.n2yo.com"
#define N2YO_SEARCH_RADIUS  70        // = 90 - 20 deg minimum elevation

// One category per call, rotating.
//
// 45 s spacing works out to 80 calls/hour, which sounds fine against a
// 100/hour limit but leaves nothing for retries - in practice we hit
// 100/100 and started getting refused. 60 s = 60 calls/hour is the
// sustainable figure.
//
// With 6 categories enabled each refreshes every 6 minutes; with 3,
// every 3 minutes. Fewer categories = fresher data, which is worth
// surfacing to the user on the filter screen.
#define SAT_CALL_SPACING_MS 60000

// N2YO echoes usage in info.transactionscount. Above this, slow right
// down rather than getting refused: being rate-limited costs us the
// whole sky, while waiting costs us one stale cycle.
#define N2YO_HOURLY_LIMIT   100
#define N2YO_BUDGET_WARN    85
#define SAT_SLOW_SPACING_MS 180000

#define SAT_STALE_MS        900000

// N2YO returns corrupt altitudes for objects with broken TLEs - one
// debris object reports 5.8e14 km. 22 such objects appeared in a single
// radius-80 response. Anything outside this band is discarded.
#define SAT_ALT_MIN_KM      100.0f
#define SAT_ALT_MAX_KM      500000.0f

// Polar-view zoom steps: the minimum elevation actually DISPLAYED.
// Must never go below (90 - N2YO_SEARCH_RADIUS), or we would be trying
// to show objects that were never fetched.
#define SKY_ZOOM_COUNT      4
#define SKY_ZOOM_ELEV_DEG   { 20.0f, 30.0f, 45.0f, 60.0f }
#define SKY_ZOOM_DEFAULT    1         // -> 30 deg

// Cap on blips drawn per frame, highest elevation first. With named
// categories the totals are modest, but Starlink alone can contribute
// ~70 objects, so keep a ceiling and report the remainder as "+N more".
#define SAT_MAX_DRAWN       220

/* Category definitions and the enabled-by-default mask. */
#include "sat_categories.h"

/* =================================================================
 *  DISPLAY GEOMETRY  -  480x480 ROUND panel
 *  Visible area is the inscribed circle; keep everything inside R_PX.
 * ================================================================= */
#define SCR_W               480
#define SCR_H               480
#define SKY_CX              240
#define SKY_CY              240
#define SKY_R_PX            210       // 30 px margin for the compass ring

#define BLIP_HIT_RADIUS_PX  28        // finger-forgiving tap capture
/*  Blip recompute + redraw interval. DO NOT drop this back to 100.
 *
 *  With LVGL direct mode + full_refresh, every redraw writes the whole
 *  ~450 KB framebuffer into PSRAM - the same bus the panel scans out of.
 *  That makes LVGL the second-largest PSRAM consumer in the system, far
 *  above anything the network does, and at 10 Hz it starved the panel
 *  and produced the flicker. Proven by test: at 2 Hz the flicker
 *  disappeared with no other change.
 *
 *  Bandwidth budget at the current 12 MHz pixel clock:
 *      scanout            24.0 MB/s   (continuous, non-negotiable)
 *      LVGL at   5 Hz    + 2.3 MB/s   <- here
 *      LVGL at  10 Hz    + 4.5 MB/s   (flickered at 16 MHz)
 *
 *  200 ms keeps blip motion smooth - aircraft cross the disc at well
 *  under a pixel per second - while leaving real headroom.
 */
#define UI_REFRESH_MS       200       // 5 Hz
#define BLIP_SMOOTH_ALPHA   0.25f     // screen-space lerp, ~4 frame settle

#define LONG_PRESS_MS       600       // above LVGL's 400 ms default so a
                                      // slow tap is not mistaken for it
#define DOUBLE_TAP_MS       300

/* =================================================================
 *  NETWORK
 * ================================================================= */
#define WIFI_CONNECT_TIMEOUT_MS  20000

// The N2YO response is ~280 KB, which is a genuinely large transfer for
// this radio. Measured throughput at this location is only tens of KB/s,
// so a 15 s budget was not survivable. HTTP_STALL_MS is the more useful
// guard: it aborts when the peer goes quiet rather than when the total
// transfer is merely slow.
#define HTTP_TIMEOUT_MS          45000
#define HTTP_STALL_MS            8000
#define NET_BACKOFF_MIN_MS       5000
#define NET_BACKOFF_MAX_MS       600000   // cap at 10 min
#define NET_HEAP_FLOOR_BYTES     30000    // restart below this to survive fragmentation
/*  Consecutive low readings required before that restart fires.
 *
 *  Internal RAM legitimately sawtooths between ~82 KB idle and ~29 KB
 *  while a response is parsed - the JSON document lives there. A single
 *  sample below the floor is therefore normal, not a leak, and rebooting
 *  on it would restart the board during ordinary work. A real leak stays
 *  low across successive loops.                                         */
#define NET_HEAP_STRIKES         3

// Reused PSRAM receive buffer, allocated once to avoid fragmenting PSRAM
// over days of polling. Largest responses MEASURED: Starlink 9.4 KB,
// aircraft at 463 km 13.5 KB.
//
// Sized by MEASUREMENT, twice over:
//   album art   42-56 KB   (the 15.5 KB first sample was not typical)
//   /me/player/queue  113,567 KB  <- the real driver
//
// The queue endpoint returns 20 FULL track objects and each one carries an
// `available_markets` array of 185 country codes, twice (track and album).
// There is no way to trim it server-side - Spotify's `fields` parameter
// only applies to playlists - so the whole thing has to be buffered or the
// parse fails with IncompleteInput, which is what broke both the queue
// list and the art prefetch that reads the next track from it.
//
// 256 KB gives >2x headroom on the largest known response. It is PSRAM,
// with ~5.5 MB free, so the margin costs nothing that matters.
#define RECV_BUFFER_BYTES        (256 * 1024)

// Largest PSRAM burst we allow before yielding the bus. The display's
// bounce buffer is 10 lines = 4800 px, which at a 16 MHz pixel clock is
// only ~300 us of tolerance before the RGB FIFO underruns and the panel
// desyncs permanently. 4 KB of PSRAM-to-PSRAM copy is roughly 100 us, so
// it stays comfortably inside that window.
#define PSRAM_COPY_CHUNK_BYTES   4096

/* =================================================================
 *  SPOTIFY (optional - compiled out unless secrets.h defines the keys)
 *
 *  Polled only while its screen is visible, so it costs nothing when you
 *  are looking at the sky. 3 s keeps the progress arc honest without
 *  hammering a per-request TLS handshake; local interpolation covers the
 *  gap between polls.
 * ================================================================= */
#define SPOTIFY_POLL_MS          3000
#define SPOTIFY_IDLE_POLL_MS     15000   // slower when nothing is playing

/*  Per-screen redraw rate. The Spotify screen animates a visualiser, so
 *  it redraws faster than the sky screens' 200 ms - but nowhere near
 *  LVGL's own 10 ms animation rate, which with full_refresh would rewrite
 *  the 450 KB framebuffer 100 times a second and bring the flicker back.
 *  150 ms (~7 Hz) looks alive and stays well inside the bandwidth budget.
 */
#define SPOTIFY_UI_REFRESH_MS    150

/*  How long after a button press the sky fetches stand aside so the next
 *  press is not queued behind a 3 s aircraft download. Long enough to
 *  cover a burst of taps (volume drags, skipping tracks), short enough
 *  that aircraft never go stale - ADSB_STALE_MS is 90 s.               */
#define SPOTIFY_PRIORITY_MS      4000

/* =================================================================
 *  SECRETS  (gitignored) - WiFi, API key, and observer position.
 * ================================================================= */
#include "secrets.h"

// Fail loudly at compile time rather than mysteriously at runtime if
// secrets.h is missing a value (e.g. an older copy after a git pull).
#if !defined(WIFI_SSID) || !defined(WIFI_PASS) || !defined(N2YO_API_KEY)
#error "secrets.h is missing WiFi or API settings - copy secrets_example.h to secrets.h"
#endif
#if !defined(OBS_LAT_DEG) || !defined(OBS_LON_DEG) || !defined(OBS_ALT_M)
#error "secrets.h must define OBS_LAT_DEG / OBS_LON_DEG / OBS_ALT_M (your location)"
#endif
