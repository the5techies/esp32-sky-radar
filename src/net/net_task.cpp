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
#include "spotify_client.h"
#include "spotify_art.h"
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

// Set while a latency-sensitive screen is showing - see NetTask_SetSkyPaused.
static volatile bool sky_paused  = false;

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
#ifdef SPOTIFY_CLIENT_ID
    Spotify_Init();
    SpotifyArt_Init();
#endif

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

        // Declared outside the #ifdef so the sky schedules below can test
        // it in a build with no Spotify credentials, where it stays false.
        bool user_is_pressing = false;

#ifdef SPOTIFY_CLIENT_ID
        /*  Spotify. Queued button presses first - those are the ones the
         *  user is waiting on - then the state poll. Polling backs off
         *  when nothing is playing so an idle account is nearly free.
         *
         *  Button presses are the only thing here a human is actually
         *  waiting on, so they jump the queue.
         *
         *  A press can arrive while this task is mid-fetch, and a fetch is
         *  not interruptible - aircraft take ~3 s and an N2YO category can
         *  take far longer. Draining the queue at the top of the loop is
         *  therefore not enough on its own: the NEXT press would queue up
         *  behind the sky fetch this iteration is about to start.
         *
         *  So after servicing a command we hold the sky fetches off for a
         *  short window. Nothing is lost - the schedules below simply run
         *  a moment later - and consecutive presses stay responsive.    */
        static uint32_t spot_active_until = 0;
        while (Spotify_ServiceCommand()) {
            spot_active_until = millis() + SPOTIFY_PRIORITY_MS;
        }
        /*  Two DIFFERENT questions, deliberately kept apart:
         *
         *  cmd_recent      - a button was just pressed, so nothing slow
         *                    should start right now.
         *  user_is_pressing- also true merely because the Spotify screen
         *                    is showing, which is what stands the sky
         *                    feeds down.
         *
         *  Album art must use the FIRST. Gating it on the second would
         *  mean art never loads while the Spotify screen is up - the only
         *  screen that displays it.                                     */
        bool cmd_recent  = (int32_t)(spot_active_until - millis()) > 0;

        // Follow-up work a command asked for (liked flag, device list),
        // deliberately on a later pass than the command itself.
        if (!cmd_recent) Spotify_ServiceDeferred();
        user_is_pressing = sky_paused || cmd_recent;

        static uint32_t last_spot_ms = 0;
        // static, not a local: the struct is ~3.9 KB and this task also
        // runs mbedTLS. Only this task touches it.
        static SpotifyState sp;
        Spotify_GetState(&sp);
        uint32_t spot_period = sp.have_playback ? SPOTIFY_POLL_MS
                                                : SPOTIFY_IDLE_POLL_MS;
        /*  Poll early when the track is DUE to have finished.
         *
         *  Progress is interpolated locally, so we already know when the
         *  song ends without asking. Waiting out the rest of a 3 s poll
         *  period after that point just delays discovering the new track -
         *  and the album art cannot start loading until we do. The 1 s
         *  floor stops this spinning if playback stalls at the end.     */
        bool track_due_to_end = sp.have_playback && sp.is_playing &&
                                sp.duration_ms &&
                                Spotify_ProgressNowMs() >= sp.duration_ms;

        if (millis() - last_spot_ms >= spot_period ||
            (track_due_to_end && millis() - last_spot_ms >= 1000)) {
            last_spot_ms = millis();
            if (Spotify_Poll()) {
                Spotify_GetState(&sp);
                if (sp.auth == SPOT_AUTH_EXPIRED) {
                    Serial.println("[spotify] AUTH EXPIRED - re-run tools/spotify_auth.py");
                } else if (sp.have_playback) {
                    Serial.printf("[spotify] %s | %s - %s | %lu/%lus vol %u%% on %s%s\n",
                                  sp.is_playing ? "PLAYING" : "paused",
                                  sp.track.title, sp.track.artist,
                                  (unsigned long)(sp.progress_ms / 1000),
                                  (unsigned long)(sp.duration_ms / 1000),
                                  sp.volume, sp.device_name,
                                  sp.liked ? " [liked]" : "");
                } else {
                    Serial.println("[spotify] nothing playing");
                }
            }
        }

        /*  Album art, IMMEDIATELY AFTER the poll and in the SAME pass.
         *
         *  It used to run before the poll, which meant a track change was
         *  discovered, the loop ended, and the cover only started loading
         *  on the next iteration - a wasted tick on top of the poll delay.
         *  Fetching here means the new URL is acted on the instant it is
         *  known.
         *
         *  Still the most droppable work in the loop: skipped while a
         *  button press is in flight, and skipped when internal RAM is too
         *  fragmented for a handshake's two contiguous 16 KB blocks.    */
        if (!cmd_recent &&
            heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) > 40000) {
            /*  Current cover first - that is what the screen is waiting
             *  for. Only if nothing was needed there do we spend the
             *  radio on the NEXT track's cover, so the prefetch can never
             *  delay the thing you are actually looking at.            */
            if (!SpotifyArt_Service()) SpotifyArt_ServicePrefetch();
        }
#endif

        /* ---- aircraft: fast, cheap, unmetered ---------------------
         * adsb.lol allows 1 req/s and the payload is ~13 KB, so this
         * runs far more often than the satellite rotation. Separate
         * schedules rather than one interleaved cycle, because the two
         * feeds have completely different cost and freshness needs.  */
        if (!user_is_pressing && now - last_ac_ms >= ADSB_POLL_MS) {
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

        if (!user_is_pressing && millis() - last_sat_ms >= spacing) {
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
                        // x4: the high-water mark is in WORDS, not bytes.
                        // This line has been under-reporting by 4x.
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

        /*  Guard against slow fragmentation of internal RAM over days.
         *
         *  This needs STRIKES, not a single sample. Internal RAM swings
         *  hard and legitimately: it sits at ~82 KB idle and dips to
         *  29-38 KB while a response is parsed, because the JSON document
         *  lives in internal RAM. Measured, the low water mark is 29 KB -
         *  already under a 30 KB floor - so a single-sample test could
         *  reboot the board in the middle of ordinary work, and liking a
         *  track adds two extra requests right at that low point.
         *
         *  The floor was meant to catch a slow leak over days, which shows
         *  up as a SUSTAINED low reading. Consecutive strikes distinguish
         *  that from the normal sawtooth.                                */
        size_t free_int = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
        static uint8_t low_strikes = 0;
        if (free_int < NET_HEAP_FLOOR_BYTES) {
            low_strikes++;
            Serial.printf("[net] internal heap low: %u B (strike %u/%u)\n",
                          (unsigned)free_int, low_strikes, NET_HEAP_STRIKES);
            if (low_strikes >= NET_HEAP_STRIKES) {
                Serial.println("[net] internal heap below floor - restarting");
                delay(200);
                ESP.restart();
            }
        } else {
            low_strikes = 0;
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

void NetTask_SetSkyPaused(bool paused) {
    bool was = sky_paused;
    sky_paused = paused;
    // Leaving the paused screen: refetch immediately rather than waiting
    // out whatever remained of the normal interval.
    if (was && !paused) {
        last_ac_ms  = 0;
        last_sat_ms = 0;
        NetTask_RequestRefresh();
    }
}

void NetTask_RequestRefresh(void) {
    if (net_handle) xTaskNotifyGive(net_handle);
}

uint32_t NetTask_CategoryMask(void)          { return enabled_mask; }
void     NetTask_SetCategoryMask(uint32_t m) { enabled_mask = m; NetTask_RequestRefresh(); }

NetStatus NetTask_Status(void) { return status; }
