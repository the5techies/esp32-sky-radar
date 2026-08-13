/******************************************************************
 *  Sky Radar - Spotify album art
 *  File: src/net/spotify_art.cpp
 ******************************************************************/

#include "spotify_art.h"

#ifdef SPOTIFY_CLIENT_ID

#include "spotify_client.h"
#include "http_json.h"
#include "../core/crash_report.h"

#include <lvgl.h>
#include <Arduino.h>
#include <string.h>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <jpeg_decoder.h>

/*  Two frames, swapped on completion. The UI may be drawing from one at
 *  any moment - LVGL renders on the other core - so the decoder always
 *  writes to the one that is NOT published, and publication is a single
 *  pointer store.                                                      */
/*  THREE frames, not two:
 *      published - what the UI is drawing right now
 *      prefetch  - the NEXT track's cover, downloaded in advance
 *      spare     - the one a new decode may write into
 *
 *  The download is 1.7-3.6 s and dominates everything else (decode is a
 *  flat ~180 ms), so the only way to make a track change feel instant is
 *  to have the next cover already decoded. Then publishing it is a single
 *  pointer store.                                                       */
static uint8_t     *frame[3]   = { nullptr, nullptr, nullptr };
static volatile int published  = -1;      // index currently safe to draw
static int          pre_idx    = -1;      // index holding a prefetched cover
static char         pre_url[128] = "";    // ...and which URL it is
static lv_img_dsc_t dsc        = {};
static uint32_t     generation = 0;

// The URL whose pixels are currently decoded, so we refetch only on change.
static char shown_url[128] = "";

/*  tjpgd needs a scratchpad. Passing our own keeps it off the internal
 *  heap at exactly the moment TLS wants large contiguous blocks - the
 *  whole reason this project ran out of memory in the first place.     */
static uint8_t *work_buf = nullptr;
#define WORK_BUF_BYTES 4096

// Decode target, before upscaling into a published frame.
static uint16_t *scratch = nullptr;
#define SCRATCH_BYTES (SPOT_ART_SRC * SPOT_ART_SRC * 2)

/*  Nearest-neighbour upscale with the dim baked in, 300 -> 480.
 *
 *  Nearest rather than bilinear on purpose: the result is dimmed to about
 *  a third of its brightness and sits behind text, so interpolation would
 *  cost four reads per pixel for a difference nobody can see at 1.6x.  */
static void upscaleDim(const uint16_t *src, uint16_t *dst) {
    for (int y = 0; y < SPOT_ART_PX; y++) {
        /*  Yield every 64 rows. This loop is 230,400 PSRAM-to-PSRAM pixel
         *  operations with no natural blocking point, and a captured reset
         *  showed TASK_WDT firing with "art fetch" as the last breadcrumb.
         *  Starving the idle task is what trips that watchdog, so give it
         *  a slot without meaningfully slowing the conversion.          */
        if ((y & 63) == 0) vTaskDelay(1);
        const uint16_t *srow = src + (y * SPOT_ART_SRC / SPOT_ART_PX) * SPOT_ART_SRC;
        uint16_t       *drow = dst + (size_t)y * SPOT_ART_PX;
        for (int x = 0; x < SPOT_ART_PX; x++) {
            uint16_t p = srow[x * SPOT_ART_SRC / SPOT_ART_PX];
            uint32_t r = (p >> 11) & 0x1F, g = (p >> 5) & 0x3F, b = p & 0x1F;
            r = (r * SPOT_ART_DIM) >> 8;
            g = (g * SPOT_ART_DIM) >> 8;
            b = (b * SPOT_ART_DIM) >> 8;
            drow[x] = (uint16_t)((r << 11) | (g << 5) | b);
        }
    }
}

bool SpotifyArt_Init(void) {
    for (int i = 0; i < 3; i++) {
        frame[i] = (uint8_t *)heap_caps_malloc(SPOT_ART_BYTES, MALLOC_CAP_SPIRAM);
        if (!frame[i]) {
            Serial.println("[art] PSRAM alloc failed - album art disabled");
            return false;
        }
        memset(frame[i], 0, SPOT_ART_BYTES);
    }
    // Internal: only 4 KB, and allocated once at boot rather than during
    // a decode, so it can never collide with a TLS handshake.
    work_buf = (uint8_t *)heap_caps_malloc(WORK_BUF_BYTES, MALLOC_CAP_INTERNAL);
    if (!work_buf) {
        Serial.println("[art] work buffer alloc failed - album art disabled");
        return false;
    }
    scratch = (uint16_t *)heap_caps_malloc(SCRATCH_BYTES, MALLOC_CAP_SPIRAM);
    if (!scratch) {
        Serial.println("[art] scratch alloc failed - album art disabled");
        return false;
    }

    dsc.header.cf         = LV_IMG_CF_TRUE_COLOR;
    dsc.header.always_zero = 0;
    dsc.header.w          = SPOT_ART_PX;
    dsc.header.h          = SPOT_ART_PX;
    dsc.data_size         = SPOT_ART_BYTES;
    dsc.data              = nullptr;

    Serial.printf("[art] ready - 2 x %d B in PSRAM\n", SPOT_ART_BYTES);
    return true;
}

const void *SpotifyArt_Image(void) {
    return (published >= 0) ? (const void *)&dsc : nullptr;
}

uint32_t SpotifyArt_Generation(void) { return generation; }

// A frame nobody is using: not on screen, not holding a prefetch.
static int spareFrame(void) {
    for (int i = 0; i < 3; i++)
        if (i != published && i != pre_idx) return i;
    return 0;   // cannot happen with 3 frames and 2 reserved
}

/*  Download, decode and upscale `url` into frame[idx]. Does NOT publish -
 *  the caller decides whether this becomes the visible cover or sits as a
 *  prefetch.                                                             */
static bool fetchInto(int idx, const char *url, const char *what) {
    Crash_Mark("art fetch", idx);

    uint32_t t_fetch = millis();
    HttpResult r = HttpJson_Request("GET", url, nullptr, 0, nullptr, 0, nullptr);
    t_fetch = millis() - t_fetch;
    if (r.status != 200 || r.truncated) {
        Serial.printf("[art] %s fetch HTTP %d%s\n", what, r.status,
                      r.truncated ? " (too big for the buffer)" : "");
        HttpJson_Release();
        return false;
    }

    const uint8_t *jpg     = (const uint8_t *)HttpJson_Body();
    size_t         jpg_len = HttpJson_BodyLen();
    if (!jpg || jpg_len < 128) {
        Serial.printf("[art] %s body too small to be a JPEG\n", what);
        HttpJson_Release();
        return false;
    }

    esp_jpeg_image_cfg_t cfg = {};
    cfg.indata      = (uint8_t *)jpg;
    cfg.indata_size = jpg_len;
    cfg.outbuf      = (uint8_t *)scratch;
    cfg.outbuf_size = SCRATCH_BYTES;
    cfg.out_format  = JPEG_IMAGE_FORMAT_RGB565;
    // Full size: the panel is bigger than the source, so there is nothing
    // to scale away. The upscale to 480 happens below.
    cfg.out_scale   = JPEG_IMAGE_SCALE_0;
    /*  LVGL is built with LV_COLOR_16_SWAP 0, i.e. native little-endian
     *  RGB565. If covers ever come out with red and blue exchanged, this
     *  flag is the one to flip - nothing else.                          */
    cfg.flags.swap_color_bytes       = 0;
    cfg.advanced.working_buffer      = work_buf;
    cfg.advanced.working_buffer_size = WORK_BUF_BYTES;

    esp_jpeg_image_output_t out = {};
    uint32_t  t0 = millis();
    esp_err_t e  = esp_jpeg_decode(&cfg, &out);
    HttpJson_Release();

    if (e != ESP_OK) {
        Serial.printf("[art] %s decode failed (%d)\n", what, (int)e);
        return false;
    }
    /*  Compare against the SOURCE size, not the displayed size. The
     *  decoder produces 300x300; the 480x480 the panel shows is made by
     *  the upscale below. Checking the wrong one rejected every valid
     *  cover with "unexpected 300x300".                                 */
    if (out.width != SPOT_ART_SRC || out.height != SPOT_ART_SRC) {
        Serial.printf("[art] %s unexpected %ux%u - skipped\n",
                      what, out.width, out.height);
        return false;
    }

    upscaleDim(scratch, (uint16_t *)frame[idx]);

    Serial.printf("[art] %s %u B | fetch %lu ms | decode+scale %lu ms\n",
                  what, (unsigned)jpg_len, (unsigned long)t_fetch,
                  (unsigned long)(millis() - t0));
    return true;
}

static void publishFrame(int idx, const char *url) {
    dsc.data  = frame[idx];   // single store - the UI never sees a half decode
    published = idx;
    generation++;
    snprintf(shown_url, sizeof(shown_url), "%s", url);
}

bool SpotifyArt_Service(void) {
    if (!frame[0] || !work_buf) return false;

    char url[128];
    Spotify_GetArtUrl(url, sizeof(url));

    // Nothing playing, or the art already on screen. Both are the common case.
    if (!url[0] || strcmp(url, shown_url) == 0) return false;

    /*  THE WHOLE POINT OF THE PREFETCH: if this is the cover we already
     *  downloaded, publishing it is a pointer store. No network, no
     *  decode, no wait - the background changes with the track.        */
    if (pre_idx >= 0 && strcmp(url, pre_url) == 0) {
        publishFrame(pre_idx, url);
        pre_idx    = -1;
        pre_url[0] = '\0';
        Serial.println("[art] published from prefetch (0 ms)");
        return true;
    }

    /*  Not prefetched - fetch it now. Mark the URL as attempted BEFORE
     *  anything that can fail, or a cover that will never load is retried
     *  on every pass: a TLS handshake per second, forever.             */
    snprintf(shown_url, sizeof(shown_url), "%s", url);

    int idx = spareFrame();
    if (!fetchInto(idx, url, "now")) return false;
    publishFrame(idx, url);
    return true;
}

bool SpotifyArt_ServicePrefetch(void) {
    if (!frame[0] || !work_buf) return false;

    char url[128];
    Spotify_GetNextArtUrl(url, sizeof(url));

    // Nothing queued, already prefetched, or it is what is on screen.
    if (!url[0]) return false;
    if (pre_idx >= 0 && strcmp(url, pre_url) == 0) return false;
    if (strcmp(url, shown_url) == 0) return false;

    int idx = spareFrame();
    // Claim the slot first so spareFrame() cannot hand it out again.
    pre_idx = idx;
    snprintf(pre_url, sizeof(pre_url), "%s", url);

    if (!fetchInto(idx, url, "next")) {
        // Keep pre_url set on failure: it stops us retrying a dead cover
        // every pass, and the live fetch will try once more when the
        // track actually arrives.
        pre_idx = -1;
        return false;
    }
    return true;
}

#endif  // SPOTIFY_CLIENT_ID
