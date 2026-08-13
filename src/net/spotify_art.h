/******************************************************************
 *  Sky Radar - Spotify album art
 *  File: src/net/spotify_art.h
 *
 *  Downloads the album cover and decodes it to an RGB565 bitmap the UI
 *  can draw directly.
 *
 *  THE SIZE DECISION
 *
 *  Spotify offers 640 / 300 / 64 px covers. We take the 300 px one -
 *  measured at ~15.5 KB, so it fits the existing 32 KB PSRAM receive
 *  buffer with room to spare - and decode it at 1/2 scale to 150x150.
 *
 *  That is deliberate. Decoding at full size would give 300x300x2 =
 *  180 KB and then need LVGL to scale it down on EVERY redraw, which
 *  means scaling work on the same PSRAM bus the RGB panel scans out of.
 *  That bus is why the panel used to flicker. Decoding once, to the exact
 *  size we draw, costs 45 KB and zero per-frame work.
 *
 *  DECODER: esp_jpeg, already bundled and linked with arduino-esp32
 *  3.3.0 (libespressif__esp_jpeg.a). No extra library to install.
 *
 *  THREADING: fetch and decode happen on net_task (core 0). The UI only
 *  ever reads a published pointer. Two buffers are swapped on completion
 *  so a half-decoded image can never reach the screen.
 ******************************************************************/

#pragma once

#include <stdint.h>
#include <stddef.h>
#include "../config/config.h"

#ifdef SPOTIFY_CLIENT_ID

/*  The cover fills the WHOLE screen as a background, so the published
 *  bitmap is panel-sized and drawn 1:1.
 *
 *  esp_jpeg can only scale DOWN (1/1, 1/2, 1/4, 1/8), and the source is
 *  300 px against a 480 px panel - so the decoder cannot produce this
 *  size. We decode at 1:1 into a scratch frame and upscale once, on the
 *  net task, into the published frame. Doing it here rather than with
 *  lv_img_set_zoom matters: LVGL would rescale on EVERY redraw, which is
 *  per-frame work on the same PSRAM bus the panel scans from.          */
#define SPOT_ART_SRC    300                               // decoded size
#define SPOT_ART_PX     480                               // displayed size
#define SPOT_ART_BYTES  (SPOT_ART_PX * SPOT_ART_PX * 2)   // RGB565, 460800

/*  How much the background is dimmed, 0-256, applied during the upscale.
 *
 *  A full-brightness cover behind white text is unreadable, and album art
 *  is unpredictable - it can be a white sleeve as easily as a dark one.
 *  Baking the dim into the bitmap once per track costs nothing per frame,
 *  whereas a translucent scrim object would mean alpha-blending the whole
 *  screen on every single redraw.                                      */
#define SPOT_ART_DIM    82

/*  Allocates the two PSRAM frames. Safe to call once at startup; returns
 *  false if PSRAM is exhausted, in which case art is simply disabled and
 *  the placeholder stays.                                              */
bool SpotifyArt_Init(void);

/*  net_task side. Fetches and decodes if the current track's art URL is
 *  not the one already shown. Returns true if a NEW image was published.
 *  Does nothing (fast) when the art is already current.                */
bool SpotifyArt_Service(void);

/*  Download and decode the NEXT queued track's cover in advance.
 *
 *  The fetch is 1.7-3.6 s and dominates the visible delay on a track
 *  change; decoding is a flat ~180 ms. Doing that work while the current
 *  song is still playing turns the change into a pointer swap.
 *
 *  Call only when the radio is otherwise idle - this is the lowest
 *  priority work in the system.                                        */
bool SpotifyArt_ServicePrefetch(void);

/*  LVGL side. Returns an lv_img_dsc_t* ready for lv_img_set_src(), or
 *  nullptr when no art has been decoded yet. Cast at the call site so
 *  this header does not need lvgl.h.                                   */
const void *SpotifyArt_Image(void);

/*  Bumped every time a new image is published. The screen redraws only
 *  when this changes, rather than re-setting the source every frame.   */
uint32_t SpotifyArt_Generation(void);

#endif  // SPOTIFY_CLIENT_ID
