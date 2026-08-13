/******************************************************************
 *  Sky Radar - Spotify client
 *  File: src/net/spotify_client.cpp
 ******************************************************************/

#include "spotify_client.h"

#ifdef SPOTIFY_CLIENT_ID

#include "http_json.h"
#include "net_task.h"
#include "../core/crash_report.h"

#include <Arduino.h>
#include <string.h>
#include <mbedtls/base64.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#define SPOT_API   "https://api.spotify.com/v1"
#define SPOT_AUTH  "https://accounts.spotify.com/api/token"

static SpotifyState      st       = {};
static SemaphoreHandle_t st_mtx   = nullptr;

static char     access_token[400] = "";
static uint32_t token_expires_ms  = 0;      // millis() when it goes stale
static char     basic_auth[160]   = "";     // base64(client_id:client_secret)

/* ---- command queue ----------------------------------------------
 * The UI must never block on a ~1.5 s TLS round trip, so presses are
 * queued here and net_task drains them. Small ring: a burst of taps
 * should not be able to grow unbounded.                              */
typedef enum {
    CMD_NONE = 0, CMD_PLAY, CMD_PAUSE, CMD_NEXT, CMD_PREV,
    CMD_SEEK, CMD_VOLUME, CMD_SHUFFLE, CMD_REPEAT,
    CMD_LIKE, CMD_UNLIKE, CMD_TRANSFER, CMD_DEVICES, CMD_QUEUE,
    CMD_PLAY_URI
} spot_cmd_t;

struct Command {
    spot_cmd_t type;
    uint32_t   value;         // ms, percent, or repeat mode
    char       text[80];      // device id - see SpotifyDevice::id on the size
};

#define CMD_RING 8
static Command  cmd_ring[CMD_RING];
static uint8_t  cmd_head = 0, cmd_tail = 0;

/*  Follow-up work a finished command asks for, done on the NEXT pass.
 *
 *  Doing it inline would mean two or three TLS handshakes chained back to
 *  back inside one command, each needing two contiguous 16 KB blocks -
 *  precisely the pile-up that made pressing "like" fatal.               */
static volatile bool want_devices = false;   // refresh the device list
static volatile bool want_liked   = false;   // re-read the liked flag
static volatile bool want_queue   = false;   // re-read the queue (next track)

static void queueCmd(spot_cmd_t t, uint32_t v = 0, const char *txt = nullptr) {
    /*  Spotify_Init runs on net_task while the LVGL task is already live,
     *  so a press during that window would be xSemaphoreTake(NULL, ...)
     *  and a hard crash. Spotify_GetState already guards this; queueCmd
     *  did not.                                                         */
    if (!st_mtx) return;
    xSemaphoreTake(st_mtx, portMAX_DELAY);
    uint8_t next = (cmd_head + 1) % CMD_RING;
    if (next != cmd_tail) {                    // drop silently if full
        cmd_ring[cmd_head].type  = t;
        cmd_ring[cmd_head].value = v;
        if (txt) snprintf(cmd_ring[cmd_head].text, sizeof(cmd_ring[0].text), "%s", txt);
        else     cmd_ring[cmd_head].text[0] = '\0';
        cmd_head = next;
    }
    xSemaphoreGive(st_mtx);
    NetTask_RequestRefresh();                  // act now, not on the next tick
}

/* ---- helpers ----------------------------------------------------- */

static void copyStr(char *dst, size_t cap, const char *src) {
    if (!src) { dst[0] = '\0'; return; }
    // LVGL's built-in fonts are ASCII; non-Latin titles would render as
    // blanks, so substitute rather than leave holes.
    size_t w = 0;
    for (size_t i = 0; src[i] && w < cap - 1; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c >= 0x20 && c < 0x7F) dst[w++] = (char)c;
        else if (c >= 0xC0 && w < cap - 2) { dst[w++] = '?'; while (src[i+1] && ((unsigned char)src[i+1] & 0xC0) == 0x80) i++; }
    }
    dst[w] = '\0';
}

bool Spotify_Init(void) {
    st_mtx = xSemaphoreCreateMutex();
    if (!st_mtx) return false;

    // Basic auth header value, built once - it never changes.
    char raw[128];
    int n = snprintf(raw, sizeof(raw), "%s:%s",
                     SPOTIFY_CLIENT_ID, SPOTIFY_CLIENT_SECRET);
    size_t olen = 0;
    mbedtls_base64_encode((unsigned char *)basic_auth, sizeof(basic_auth), &olen,
                          (const unsigned char *)raw, n);
    basic_auth[olen] = '\0';

    st.auth = SPOT_AUTH_NONE;
    Serial.println("[spotify] init ok");
    return true;
}

/*  Exchange the refresh token for an access token.
 *
 *  Spotify MAY return a rotated refresh token. We use it for this session
 *  but deliberately do NOT persist it: writing flash stalls the PSRAM
 *  cache and glitches the RGB panel. It is logged instead so secrets.h
 *  can be updated by hand. (Measured: with this client_secret flow, no
 *  rotation actually occurs.)
 */
static bool refreshToken(void) {
    char body[400];
    int n = snprintf(body, sizeof(body),
                     "grant_type=refresh_token&refresh_token=%s",
                     SPOTIFY_REFRESH_TOKEN);

    char authhdr[200];
    snprintf(authhdr, sizeof(authhdr), "Basic %s", basic_auth);
    HttpHeader h[] = { { "Authorization", authhdr } };

    HttpResult r = HttpJson_Request("POST", SPOT_AUTH, h, 1, body, n,
                                    "application/x-www-form-urlencoded");

    if (r.status == 400 || r.status == 401) {
        // The refresh token is dead - Spotify expires them after ~6 months.
        // Nothing the device can do; the user must re-run the helper.
        Serial.println("[spotify] refresh token REJECTED - re-run tools/spotify_auth.py");
        xSemaphoreTake(st_mtx, portMAX_DELAY);
        st.auth = SPOT_AUTH_EXPIRED;
        xSemaphoreGive(st_mtx);
        return false;
    }
    if (r.status != 200) {
        Serial.printf("[spotify] token refresh HTTP %d\n", r.status);
        xSemaphoreTake(st_mtx, portMAX_DELAY);
        st.auth = SPOT_AUTH_ERROR;
        xSemaphoreGive(st_mtx);
        return false;
    }

    JsonDocument filter;
    filter["access_token"]  = true;
    filter["expires_in"]    = true;
    filter["refresh_token"] = true;
    if (!HttpJson_Parse(filter)) return false;

    JsonDocument &d = HttpJson_Doc();
    const char *at = d["access_token"] | "";
    if (!at[0]) { HttpJson_Release(); return false; }

    snprintf(access_token, sizeof(access_token), "%s", at);
    uint32_t ttl = d["expires_in"] | 3600;
    // Refresh 5 minutes early so a request never races the expiry.
    token_expires_ms = millis() + (ttl > 300 ? (ttl - 300) : ttl) * 1000UL;

    const char *rot = d["refresh_token"] | "";
    if (rot[0]) {
        Serial.println("[spotify] NOTE: a rotated refresh token was issued.");
        Serial.printf ("[spotify] update secrets.h with: %s\n", rot);
    }
    HttpJson_Release();

    xSemaphoreTake(st_mtx, portMAX_DELAY);
    st.auth = SPOT_AUTH_OK;
    xSemaphoreGive(st_mtx);
    Serial.printf("[spotify] access token ok (%lus)\n", (unsigned long)ttl);
    return true;
}

static bool ensureToken(void) {
    if (st.auth == SPOT_AUTH_EXPIRED) return false;    // pointless to retry
    if (access_token[0] && (int32_t)(token_expires_ms - millis()) > 0) return true;
    return refreshToken();
}

// Authorised request. Returns the HTTP status (or negative on transport error).
static int apiRequest(const char *method, const char *path,
                      const char *body = nullptr, const char *ctype = nullptr) {
    if (!ensureToken()) return -1;

    char url[320];
    snprintf(url, sizeof(url), "%s%s", SPOT_API, path);

    char bearer[420];
    snprintf(bearer, sizeof(bearer), "Bearer %s", access_token);
    HttpHeader h[] = { { "Authorization", bearer } };

    HttpResult r = HttpJson_Request(method, url, h, 1,
                                    body, body ? strlen(body) : 0, ctype);

    if (r.status == 401) {
        // Token died early. Refresh once and retry - not a loop.
        access_token[0] = '\0';
        if (!ensureToken()) return 401;
        snprintf(bearer, sizeof(bearer), "Bearer %s", access_token);
        HttpHeader h2[] = { { "Authorization", bearer } };
        r = HttpJson_Request(method, url, h2, 1,
                             body, body ? strlen(body) : 0, ctype);
    }
    return r.status;
}

/* ---- polling ------------------------------------------------------ */

bool Spotify_Poll(void) {
    int code = apiRequest("GET", "/me/player");

    if (code == 204) {
        // Normal and common: nothing is playing on any device.
        xSemaphoreTake(st_mtx, portMAX_DELAY);
        st.have_playback = false;
        st.is_playing    = false;
        st.updated_ms    = millis();
        xSemaphoreGive(st_mtx);
        HttpJson_Release();
        return true;
    }
    // Both early exits release too: an unparsed body still holds internal
    // RAM that the next TLS handshake needs.
    if (code != 200) { HttpJson_Release(); return false; }

    JsonDocument f;
    f["is_playing"]   = true;
    f["progress_ms"]  = true;
    f["shuffle_state"] = true;
    f["repeat_state"]  = true;
    /*  The playback CONTEXT - the album, playlist or collection the queue
     *  came from. Needed to jump to a track from the queue list without
     *  destroying the queue: playing a bare track URI replaces everything
     *  that was lined up, whereas an offset within the context keeps it. */
    f["context"]["uri"] = true;
    f["device"]["name"]              = true;
    f["device"]["volume_percent"]    = true;
    f["device"]["supports_volume"]   = true;
    f["item"]["id"]       = true;
    f["item"]["name"]     = true;
    f["item"]["duration_ms"] = true;
    f["item"]["album"]["name"] = true;
    JsonObject img = f["item"]["album"]["images"].add<JsonObject>();
    img["url"]    = true;
    img["width"]  = true;
    JsonObject ar = f["item"]["artists"].add<JsonObject>();
    ar["name"] = true;
    f["actions"]["disallows"] = true;

    if (!HttpJson_Parse(f)) return false;
    JsonDocument &d = HttpJson_Doc();

    xSemaphoreTake(st_mtx, portMAX_DELAY);

    st.have_playback = true;
    // A player object came back at all, so something is active again.
    st.no_active_device = false;
    st.is_playing    = d["is_playing"]    | false;
    st.shuffle       = d["shuffle_state"] | false;
    snprintf(st.context_uri, sizeof(st.context_uri), "%s",
             d["context"]["uri"] | "");
    const char *rep  = d["repeat_state"]  | "off";
    st.repeat = !strcmp(rep, "track")   ? SPOT_REPEAT_TRACK
              : !strcmp(rep, "context") ? SPOT_REPEAT_CONTEXT
                                        : SPOT_REPEAT_OFF;

    copyStr(st.device_name, sizeof(st.device_name), d["device"]["name"] | "");
    st.volume           = d["device"]["volume_percent"]  | 0;
    st.volume_supported = d["device"]["supports_volume"] | true;

    char new_id[24];
    copyStr(new_id, sizeof(new_id), d["item"]["id"] | "");
    bool track_changed = strcmp(new_id, st.track.track_id) != 0;

    snprintf(st.track.track_id, sizeof(st.track.track_id), "%s", new_id);
    copyStr(st.track.title, sizeof(st.track.title), d["item"]["name"] | "");
    copyStr(st.track.album, sizeof(st.track.album),
            d["item"]["album"]["name"] | "");

    JsonArray artists = d["item"]["artists"].as<JsonArray>();
    if (!artists.isNull() && artists.size() > 0)
        copyStr(st.track.artist, sizeof(st.track.artist), artists[0]["name"] | "");

    st.progress_ms    = d["progress_ms"] | 0;
    st.duration_ms    = d["item"]["duration_ms"] | 0;
    st.progress_rx_ms = millis();

    // Pick the ~300 px image: big enough to look good, small enough to
    // decode quickly. The images array is ordered largest first.
    if (track_changed) {
        st.art_url[0] = '\0';
        JsonArray imgs = d["item"]["album"]["images"].as<JsonArray>();
        if (!imgs.isNull()) {
            for (JsonObject im : imgs) {
                int w = im["width"] | 0;
                if (w >= 200 && w <= 400) {
                    snprintf(st.art_url, sizeof(st.art_url), "%s", im["url"] | "");
                    break;
                }
            }
            if (!st.art_url[0] && imgs.size())
                snprintf(st.art_url, sizeof(st.art_url), "%s",
                         imgs[imgs.size() - 1]["url"] | "");
        }
    }

    /*  `disallows` lists what is NOT permitted right now, so absence means
     *  allowed. Drives greying-out instead of letting a press fail. */
    JsonObject dis = d["actions"]["disallows"];
    st.can_pause   = !(dis["pausing"]              | false);
    st.can_play    = !(dis["resuming"]             | false);
    st.can_next    = !(dis["skipping_next"]        | false);
    st.can_prev    = !(dis["skipping_prev"]        | false);
    st.can_seek    = !(dis["seeking"]              | false);
    st.can_shuffle = !(dis["toggling_shuffle"]     | false);
    st.can_repeat  = !(dis["toggling_repeat_context"] | false);

    st.updated_ms = millis();
    xSemaphoreGive(st_mtx);

    HttpJson_Release();

    /*  A new track means the liked flag is stale. Flag it rather than
     *  fetching inline - one command should not chain handshakes.      */
    if (track_changed && st.track.track_id[0]) {
        want_liked = true;
        // Also refresh the queue: it names the NEXT song, whose cover the
        // prefetcher downloads while this one is still playing.
        want_queue = true;
    }
    return true;
}

/*  Re-read whether the current track is in the library.
 *
 *  Deliberately its own function and its own network pass. It is needed
 *  after a track change AND after a like/unlike - if it only ran on a
 *  track change, liking the song you are listening to would never update
 *  the flag, and the UI would paint the heart green and then snap it back
 *  on the very next frame. That was the reported bug.                  */
bool Spotify_FetchLiked(void) {
    char id[32];
    xSemaphoreTake(st_mtx, portMAX_DELAY);
    snprintf(id, sizeof(id), "%s", st.track.track_id);
    xSemaphoreGive(st_mtx);
    if (!id[0]) return false;

    char path[80];
    snprintf(path, sizeof(path), "/me/tracks/contains?ids=%s", id);
    if (apiRequest("GET", path) != 200) { HttpJson_Release(); return false; }

    JsonDocument bf;
    bf[0] = true;
    if (!HttpJson_Parse(bf)) { HttpJson_Release(); return false; }

    JsonArray a = HttpJson_Doc().as<JsonArray>();
    xSemaphoreTake(st_mtx, portMAX_DELAY);
    st.liked = (!a.isNull() && a.size() > 0) ? (bool)a[0] : false;
    xSemaphoreGive(st_mtx);
    HttpJson_Release();
    return true;
}

bool Spotify_FetchDevices(void) {
    if (apiRequest("GET", "/me/player/devices") != 200) return false;

    JsonDocument f;
    JsonObject dv = f["devices"].add<JsonObject>();
    dv["id"] = true; dv["name"] = true; dv["type"] = true;
    dv["is_active"] = true; dv["volume_percent"] = true;
    if (!HttpJson_Parse(f)) return false;

    xSemaphoreTake(st_mtx, portMAX_DELAY);
    st.device_count = 0;
    for (JsonObject d : HttpJson_Doc()["devices"].as<JsonArray>()) {
        if (st.device_count >= SPOTIFY_MAX_DEVICES) break;
        SpotifyDevice *o = &st.devices[st.device_count++];
        snprintf(o->id, sizeof(o->id), "%s", d["id"] | "");
        copyStr(o->name, sizeof(o->name), d["name"] | "");
        copyStr(o->type, sizeof(o->type), d["type"] | "");
        o->volume = d["volume_percent"] | 0;
        o->active = d["is_active"] | false;
    }
    uint16_t n = st.device_count;
    xSemaphoreGive(st_mtx);
    HttpJson_Release();

    Serial.printf("[spotify] %u devices\n", n);
    return true;
}

bool Spotify_FetchQueue(void) {
    if (apiRequest("GET", "/me/player/queue") != 200) return false;

    JsonDocument f;
    JsonObject q = f["queue"].add<JsonObject>();
    q["name"] = true;
    // The id is what lets a tap on the list jump to that track.
    q["id"]   = true;
    JsonObject qa = q["artists"].add<JsonObject>();
    qa["name"] = true;
    // Album images too: the FIRST queue entry is the next song, and its
    // cover is what the art prefetcher downloads ahead of time.
    JsonObject qi = q["album"]["images"].add<JsonObject>();
    qi["url"] = true; qi["width"] = true;
    if (!HttpJson_Parse(f)) { HttpJson_Release(); return false; }

    xSemaphoreTake(st_mtx, portMAX_DELAY);
    st.queue_count      = 0;
    st.next_art_url[0]  = '\0';
    for (JsonObject t : HttpJson_Doc()["queue"].as<JsonArray>()) {
        if (st.queue_count >= SPOTIFY_MAX_QUEUE) break;
        bool first = (st.queue_count == 0);
        SpotifyTrack *o = &st.queue[st.queue_count++];
        copyStr(o->title, sizeof(o->title), t["name"] | "");
        snprintf(o->track_id, sizeof(o->track_id), "%s", t["id"] | "");
        JsonArray ar = t["artists"].as<JsonArray>();
        if (!ar.isNull() && ar.size())
            copyStr(o->artist, sizeof(o->artist), ar[0]["name"] | "");

        if (first) {
            // Same ~300 px choice as the now-playing art, so the
            // prefetched URL matches the one we will ask for later
            // EXACTLY - the prefetch is only usable if the strings agree.
            JsonArray imgs = t["album"]["images"].as<JsonArray>();
            if (!imgs.isNull()) {
                for (JsonObject im : imgs) {
                    int w = im["width"] | 0;
                    if (w >= 200 && w <= 400) {
                        snprintf(st.next_art_url, sizeof(st.next_art_url),
                                 "%s", im["url"] | "");
                        break;
                    }
                }
                if (!st.next_art_url[0] && imgs.size())
                    snprintf(st.next_art_url, sizeof(st.next_art_url), "%s",
                             imgs[imgs.size() - 1]["url"] | "");
            }
        }
    }
    uint16_t n = st.queue_count;
    xSemaphoreGive(st_mtx);
    HttpJson_Release();
    Serial.printf("[spotify] queue: %u tracks\n", n);
    return true;
}

/* ---- command execution (net_task) --------------------------------- */

bool Spotify_ServiceDeferred(void) {
    if (want_liked)   { want_liked = false;   Spotify_FetchLiked();   return true; }
    if (want_devices) { want_devices = false; Spotify_FetchDevices(); return true; }
    if (want_queue)   { want_queue   = false; Spotify_FetchQueue();   return true; }
    return false;
}

bool Spotify_ServiceCommand(void) {
    Command c;
    xSemaphoreTake(st_mtx, portMAX_DELAY);
    if (cmd_tail == cmd_head) { xSemaphoreGive(st_mtx); return false; }
    c = cmd_ring[cmd_tail];
    cmd_tail = (cmd_tail + 1) % CMD_RING;
    xSemaphoreGive(st_mtx);

    char path[160];
    int  code = 0;

    /*  Breadcrumb into RTC memory before the request. If the board resets
     *  during this command, the next boot prints which command it was and
     *  what the heap looked like - the evidence that a USB-CDC panic
     *  never manages to deliver.                                        */
    Crash_Mark("spotify cmd", (int)c.type);

    switch (c.type) {
        case CMD_PLAY:    code = apiRequest("PUT",  "/me/player/play");  break;
        case CMD_PAUSE:   code = apiRequest("PUT",  "/me/player/pause"); break;
        case CMD_NEXT:    code = apiRequest("POST", "/me/player/next");  break;
        case CMD_PREV:    code = apiRequest("POST", "/me/player/previous"); break;

        case CMD_SEEK:
            snprintf(path, sizeof(path), "/me/player/seek?position_ms=%lu",
                     (unsigned long)c.value);
            code = apiRequest("PUT", path);
            break;

        case CMD_VOLUME:
            snprintf(path, sizeof(path), "/me/player/volume?volume_percent=%lu",
                     (unsigned long)c.value);
            code = apiRequest("PUT", path);
            break;

        case CMD_SHUFFLE:
            snprintf(path, sizeof(path), "/me/player/shuffle?state=%s",
                     c.value ? "true" : "false");
            code = apiRequest("PUT", path);
            break;

        case CMD_REPEAT: {
            const char *m = c.value == SPOT_REPEAT_TRACK   ? "track"
                          : c.value == SPOT_REPEAT_CONTEXT ? "context" : "off";
            snprintf(path, sizeof(path), "/me/player/repeat?state=%s", m);
            code = apiRequest("PUT", path);
            break;
        }

        case CMD_LIKE:
        case CMD_UNLIKE: {
            /*  The id was captured when the BUTTON WAS PRESSED, not now.
             *  A command can sit in the ring for a poll period or more, and
             *  reading st.track here would like whatever is playing at
             *  service time - the next song, if it just advanced.        */
            char id[32];
            snprintf(id, sizeof(id), "%s", c.text);
            if (!id[0]) {   // pre-existing queue entry, or nothing playing
                xSemaphoreTake(st_mtx, portMAX_DELAY);
                snprintf(id, sizeof(id), "%s", st.track.track_id);
                xSemaphoreGive(st_mtx);
            }
            if (!id[0]) return true;
            snprintf(path, sizeof(path), "/me/tracks?ids=%s", id);
            code = apiRequest(c.type == CMD_LIKE ? "PUT" : "DELETE", path);
            break;
        }

        case CMD_TRANSFER: {
            char body[160];
            snprintf(body, sizeof(body), "{\"device_ids\":[\"%s\"],\"play\":true}",
                     c.text);
            code = apiRequest("PUT", "/me/player", body, "application/json");
            break;
        }

        /*  Jump to a track picked from the queue list.
         *
         *  Two shapes, and the difference matters. With a CONTEXT (album,
         *  playlist, Liked Songs) we send context_uri + an offset, which
         *  jumps within that context and leaves everything after it queued
         *  up. Sending a bare track URI instead would play that one song
         *  and DISCARD the rest of the queue - technically "working", but
         *  it quietly throws away what the user was listening to.
         *
         *  The bare-URI form is only the fallback for when there is no
         *  context at all, where nothing can be preserved anyway.        */
        case CMD_PLAY_URI: {
            char body[240];
            char ctx[128];
            xSemaphoreTake(st_mtx, portMAX_DELAY);
            snprintf(ctx, sizeof(ctx), "%s", st.context_uri);
            xSemaphoreGive(st_mtx);

            if (ctx[0]) {
                snprintf(body, sizeof(body),
                         "{\"context_uri\":\"%s\",\"offset\":{\"uri\":"
                         "\"spotify:track:%s\"}}", ctx, c.text);
            } else {
                snprintf(body, sizeof(body),
                         "{\"uris\":[\"spotify:track:%s\"]}", c.text);
            }
            code = apiRequest("PUT", "/me/player/play", body,
                              "application/json");
            break;
        }

        case CMD_DEVICES: Spotify_FetchDevices(); return true;
        case CMD_QUEUE:   Spotify_FetchQueue();   return true;
        default: return true;
    }

    /*  Log the failure BEFORE releasing the buffer.
     *
     *  Spotify puts the real explanation in the response body - a 403 can
     *  be PREMIUM_REQUIRED, but it can equally be a restriction on the
     *  device or the action. Guessing at it in the log (this used to say
     *  "Premium required" unconditionally) sent this investigation the
     *  wrong way once already, so print what the server actually said.  */
    if (code < 200 || code >= 300) {
        const char *b   = HttpJson_Body();
        size_t      len = HttpJson_BodyLen();
        Serial.printf("[spotify] cmd %d -> HTTP %d  %.*s\n",
                      (int)c.type, code,
                      (int)(len > 200 ? 200 : len), b ? b : "");
    }

    /*  Stack headroom after every command, not once per satellite
     *  rotation. The board resets on "like" with 49 KB of largest free
     *  block, which rules out an allocation failure - a stack overflow is
     *  the other way to die without a recoverable message here, and until
     *  now this task's stack has never once been measured. x4 because the
     *  high-water mark is in words.                                     */
    Serial.printf("[spotify] cmd %d done, net stack free %u B\n",
                  (int)c.type,
                  (unsigned)uxTaskGetStackHighWaterMark(nullptr));

    /*  Hand back the response buffer.
     *
     *  Every branch above ran a request, and a command response is not
     *  empty - Spotify returns a snapshot id. Nothing parses it, so
     *  without this the JSON pool keeps whatever capacity the last parse
     *  left it holding, and that capacity is INTERNAL RAM - the same pool
     *  mbedTLS allocates from for the next handshake.                   */
    HttpJson_Release();

    /*  404 means NO ACTIVE DEVICE - Spotify has nowhere to send the
     *  command. Expected whenever nothing has been playing; the UI points
     *  the user at the device picker rather than showing an error.      */
    if (code == 404) {
        Serial.println("[spotify] no active device - hold to pick one");
        xSemaphoreTake(st_mtx, portMAX_DELAY);
        st.no_active_device = true;
        want_devices        = true;   // serviced next pass, NOT inline
        xSemaphoreGive(st_mtx);
    } else if (code == 200 || code == 204) {
        xSemaphoreTake(st_mtx, portMAX_DELAY);
        st.no_active_device = false;

        /*  Trust the ACCEPTED COMMAND, do not re-read the library.
         *
         *  Spotify's library is eventually consistent: /me/tracks returns
         *  200 as soon as the write is accepted, but /me/tracks/contains
         *  can still answer `false` for a second or so afterwards. Asking
         *  it straight away is a race we lose more often than not.
         *
         *  That produced the "press like twice" bug: the button went
         *  green on the optimistic echo, the immediate contains check came
         *  back false, and when the echo expired it flipped to white. Only
         *  the second press appeared to stick. Unlike looked fine purely
         *  because a stale `false` happens to be the answer you wanted.
         *
         *  Spotify accepted the change, so the change IS the truth. The
         *  next track change re-reads it anyway.                        */
        if (c.type == CMD_LIKE || c.type == CMD_UNLIKE) {
            st.liked = (c.type == CMD_LIKE);
        }
        xSemaphoreGive(st_mtx);
    }
    return true;
}

/* ---- UI-side API --------------------------------------------------- */

void Spotify_CmdPlayPause(bool play) { queueCmd(play ? CMD_PLAY : CMD_PAUSE); }
void Spotify_CmdNext(void)           { queueCmd(CMD_NEXT); }
void Spotify_CmdPrev(void)           { queueCmd(CMD_PREV); }
void Spotify_CmdSeek(uint32_t ms)    { queueCmd(CMD_SEEK, ms); }
void Spotify_CmdVolume(uint8_t pct)  { queueCmd(CMD_VOLUME, pct); }
void Spotify_CmdShuffle(bool on)     { queueCmd(CMD_SHUFFLE, on ? 1 : 0); }
void Spotify_CmdRepeat(spot_repeat_t m) { queueCmd(CMD_REPEAT, (uint32_t)m); }
void Spotify_CmdLike(bool liked) {
    // Capture the track id NOW: by the time this is serviced the song may
    // have advanced, and the like would land on the wrong one.
    char id[32];
    if (st_mtx) {
        xSemaphoreTake(st_mtx, portMAX_DELAY);
        snprintf(id, sizeof(id), "%s", st.track.track_id);
        xSemaphoreGive(st_mtx);
    } else id[0] = '\0';
    queueCmd(liked ? CMD_LIKE : CMD_UNLIKE, 0, id);
}
void Spotify_CmdTransfer(const char *id) { queueCmd(CMD_TRANSFER, 0, id); }
void Spotify_CmdPlayTrack(const char *track_id) { queueCmd(CMD_PLAY_URI, 0, track_id); }
void Spotify_RequestDevices(void)    { queueCmd(CMD_DEVICES); }
void Spotify_RequestQueue(void)      { queueCmd(CMD_QUEUE); }

void Spotify_GetState(SpotifyState *out) {
    if (!out || !st_mtx) return;
    xSemaphoreTake(st_mtx, portMAX_DELAY);
    *out = st;
    xSemaphoreGive(st_mtx);
}

void Spotify_GetNextArtUrl(char *out, size_t cap) {
    if (!out || !cap) return;
    out[0] = '\0';
    if (!st_mtx) return;
    xSemaphoreTake(st_mtx, portMAX_DELAY);
    snprintf(out, cap, "%s", st.next_art_url);
    xSemaphoreGive(st_mtx);
}

void Spotify_GetArtUrl(char *out, size_t cap) {
    if (!out || !cap) return;
    out[0] = '\0';
    if (!st_mtx) return;
    xSemaphoreTake(st_mtx, portMAX_DELAY);
    snprintf(out, cap, "%s", st.art_url);
    xSemaphoreGive(st_mtx);
}

uint32_t Spotify_ProgressNowMs(void) {
    xSemaphoreTake(st_mtx, portMAX_DELAY);
    uint32_t p = st.progress_ms;
    uint32_t d = st.duration_ms;
    bool     playing = st.is_playing;
    uint32_t age = millis() - st.progress_rx_ms;
    xSemaphoreGive(st_mtx);

    // Interpolate between polls so the progress arc moves smoothly rather
    // than stepping once per poll - the same trick the radar uses for blips.
    if (playing) p += age;
    return (d && p > d) ? d : p;
}

#endif  // SPOTIFY_CLIENT_ID
