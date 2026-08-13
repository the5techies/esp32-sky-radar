/******************************************************************
 *  Sky Radar - Spotify client
 *  File: src/net/spotify_client.h
 *
 *  A REMOTE CONTROL, not a player. The ESP32 cannot play audio through
 *  Spotify - Connect needs an SDK that does not exist for this chip - so
 *  everything here acts on whatever device is already playing (phone,
 *  laptop, speaker). With no active device the control endpoints fail,
 *  which is why the device picker matters as much as the transport
 *  buttons.
 *
 *  AUTH
 *  ----
 *  OAuth2 authorisation-code flow. The browser consent step happens once
 *  on a PC via tools/spotify_auth.py; the resulting refresh token lives
 *  in secrets.h and is traded for ~1 hour access tokens here.
 *
 *  Spotify may hand back a ROTATED refresh token. We deliberately do NOT
 *  persist it: writing flash stalls the PSRAM cache, starves the RGB
 *  panel and glitches the display. The new token is used for the current
 *  session and logged so secrets.h can be updated by hand. Refresh
 *  tokens last ~6 months, after which re-run the helper.
 *
 *  THREADING
 *  ---------
 *  Every function here blocks and must be called from net_task only.
 *  The UI reads a mutex-protected snapshot and queues commands, exactly
 *  as it does for the radar screens.
 ******************************************************************/

#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>   // size_t, for Spotify_GetArtUrl

#include "../config/config.h"

#ifdef SPOTIFY_CLIENT_ID

#define SPOTIFY_MAX_DEVICES   8
#define SPOTIFY_MAX_QUEUE     10
#define SPOTIFY_TEXT_LEN      64

typedef enum {
    SPOT_REPEAT_OFF = 0,
    SPOT_REPEAT_TRACK,
    SPOT_REPEAT_CONTEXT
} spot_repeat_t;

typedef enum {
    SPOT_AUTH_NONE = 0,   // no token yet
    SPOT_AUTH_OK,
    SPOT_AUTH_EXPIRED,    // refresh token rejected - user must re-authorise
    SPOT_AUTH_ERROR
} spot_auth_t;

struct SpotifyDevice {
    /*  NOT 42. A plain Spotify device id is 40 hex chars, but Alexa
     *  devices report a UUID plus a suffix - "…-9fab31c9c4ee_amzn_1" is
     *  43 - so 42 silently truncated it, every transfer was sent with a
     *  malformed id, and playback could never be activated at all.      */
    char    id[80];
    char    name[SPOTIFY_TEXT_LEN];
    char    type[16];        // Computer / Smartphone / Speaker
    uint8_t volume;
    bool    active;
};

struct SpotifyTrack {
    char track_id[24];
    char title[SPOTIFY_TEXT_LEN];
    char artist[SPOTIFY_TEXT_LEN];
    char album[SPOTIFY_TEXT_LEN];
};

struct SpotifyState {
    spot_auth_t auth;

    bool     have_playback;      // false = nothing playing anywhere
    bool     is_playing;
    bool     shuffle;
    spot_repeat_t repeat;
    bool     liked;

    SpotifyTrack track;
    char     art_url[128];
    /*  The album / playlist / collection the current queue came from.
     *  Needed to jump to a queued track without discarding the queue.   */
    char     context_uri[128];
    /*  Cover of the NEXT queued track. Downloaded ahead of time so a
     *  track change is a pointer swap rather than a 2-4 s fetch.       */
    char     next_art_url[128];

    uint32_t progress_ms;
    uint32_t duration_ms;
    uint32_t progress_rx_ms;     // millis() when progress_ms was read, for
                                 // local interpolation between polls

    uint8_t  volume;             // 0..100
    bool     volume_supported;
    char     device_name[SPOTIFY_TEXT_LEN];

    /*  Set when a command came back 404 NO_ACTIVE_DEVICE. This is the
     *  normal state whenever nothing has played for a while - Spotify
     *  keeps the device list but marks every entry inactive, and then
     *  every control endpoint refuses. It is NOT an error to report as
     *  one: the fix is always "pick a device", so the UI says exactly
     *  that instead of silently reverting the button.                   */
    bool     no_active_device;

    /* Spotify tells us what this account/device actually permits. Grey the
     * controls out rather than letting them fail silently. */
    bool     can_play, can_pause, can_next, can_prev, can_seek;
    bool     can_shuffle, can_repeat;

    uint16_t device_count;
    SpotifyDevice devices[SPOTIFY_MAX_DEVICES];

    uint16_t queue_count;
    SpotifyTrack queue[SPOTIFY_MAX_QUEUE];

    uint32_t updated_ms;
};

bool Spotify_Init(void);

/* ---- net_task side ---------------------------------------------- */
// Poll playback state. Cheap enough to call every few seconds.
bool Spotify_Poll(void);
// Refresh the device list / queue - only when those views are opened.
bool Spotify_FetchDevices(void);
bool Spotify_FetchQueue(void);
// Runs one queued command, if any. Returns true if it did something.
bool Spotify_ServiceCommand(void);

/*  Follow-up work a finished command asked for - refreshing the liked
 *  flag or the device list. Kept OUT of the command itself so one press
 *  never chains two or three TLS handshakes back to back. Call once per
 *  net_task pass; returns true if it did something.                    */
bool Spotify_ServiceDeferred(void);
bool Spotify_FetchLiked(void);

/* ---- UI side (LVGL thread) --------------------------------------
 * Commands are queued, never sent inline: a TLS round trip is ~1.5 s and
 * the UI must not block. Each call also wakes net_task.             */
void Spotify_CmdPlayPause(bool play);
void Spotify_CmdNext(void);
void Spotify_CmdPrev(void);
void Spotify_CmdSeek(uint32_t position_ms);
void Spotify_CmdVolume(uint8_t percent);
void Spotify_CmdShuffle(bool on);
void Spotify_CmdRepeat(spot_repeat_t mode);
void Spotify_CmdLike(bool liked);
void Spotify_CmdTransfer(const char *device_id);

/*  Play a specific track chosen from the queue list. Jumps within the
 *  current context where there is one, so the rest of the queue survives.
 *  Takes the bare 22-character track id, not a full URI.               */
void Spotify_CmdPlayTrack(const char *track_id);
void Spotify_RequestDevices(void);
void Spotify_RequestQueue(void);

// Snapshot for rendering. Never blocks on the network.
void Spotify_GetState(SpotifyState *out);

/*  Just the album-art URL, without copying the whole ~3.9 KB state.
 *  The art fetcher checks this on every net_task pass, and a full struct
 *  copy for a 128-byte string would be wasteful on a 16 KB stack that
 *  also runs mbedTLS.                                                   */
void Spotify_GetArtUrl(char *out, size_t cap);
void Spotify_GetNextArtUrl(char *out, size_t cap);

// Progress with local interpolation applied - what the progress arc should
// show right now, between polls.
uint32_t Spotify_ProgressNowMs(void);

#endif  // SPOTIFY_CLIENT_ID
