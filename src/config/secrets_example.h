/******************************************************************
 *  Sky Radar - SECRETS TEMPLATE
 *  File: src/config/secrets_example.h
 *
 *  Copy this file to  src/config/secrets.h  and fill in your values.
 *
 *      cp src/config/secrets_example.h src/config/secrets.h
 *
 *  secrets.h is listed in .gitignore and must never be committed.
 ******************************************************************/

#pragma once

/* ---- WiFi -------------------------------------------------------- */
#define WIFI_SSID       "your-wifi-name"
#define WIFI_PASS       "your-wifi-password"

/* ---- N2YO satellite API ------------------------------------------
 * Free key from https://www.n2yo.com/api/ - register an account and the
 * key appears in your profile. The free tier allows 100 "above" calls
 * per hour, which the firmware budgets for automatically.
 *
 * The aircraft feeds (adsb.fi / airplanes.live / adsb.lol) and the route
 * database (adsbdb.com) need no key at all.
 * ------------------------------------------------------------------ */
#define N2YO_API_KEY    "PASTE_YOUR_N2YO_KEY_HERE"

/* ---- Where you are ----------------------------------------------
 * Everything on screen is computed relative to this point: satellite
 * azimuth and elevation, aircraft bearing and range, and the API query
 * centres. Get it wrong and the display is confidently incorrect rather
 * than obviously broken.
 *
 * Decimal degrees. North and East are positive; South and West negative.
 * Altitude is metres above sea level - approximate is fine, it barely
 * affects the geometry.
 *
 * Easiest source: right-click your location in Google Maps and copy the
 * coordinates it shows.
 *
 * This lives in secrets.h rather than config.h on purpose. A precise
 * home location is personal data, and unlike an API key it cannot be
 * rotated once it has been published.
 *
 * The values below are Kochi city centre as a harmless placeholder -
 * replace them with your own.
 * ------------------------------------------------------------------ */
#define OBS_LAT_DEG      9.9312
#define OBS_LON_DEG     76.2673
#define OBS_ALT_M       5.0

/* ---- Spotify (OPTIONAL) -------------------------------------------
 * Leave these commented out and the Spotify screen is compiled out
 * entirely - the sky radar works exactly as before.
 *
 * To enable it:
 *   1. Create an app at https://developer.spotify.com/dashboard
 *   2. Add this exact redirect URI to it:
 *          http://127.0.0.1:8888/callback
 *   3. Run the helper once on your PC:
 *          python tools/spotify_auth.py <client_id> <client_secret>
 *   4. Paste the three lines it prints below.
 *
 * Playback CONTROL requires Spotify Premium - that is Spotify's rule, not
 * ours. On a free account the display still works but the transport
 * buttons are greyed out.
 *
 * The refresh token is as sensitive as a password: it grants ongoing
 * access to your account. Spotify expires it after about 6 months, after
 * which re-run the helper.
 * ------------------------------------------------------------------ */
//#define SPOTIFY_CLIENT_ID     "your-client-id"
//#define SPOTIFY_CLIENT_SECRET "your-client-secret"
//#define SPOTIFY_REFRESH_TOKEN "your-refresh-token"
