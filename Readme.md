# Sky Radar

A desk ornament that shows the **aircraft and satellites actually passing over
your house**, live, on a 480x480 round display.

Two swipeable screens. Satellites get a polar sky view — zenith at the centre,
horizon at the rim, North up — so it reads like a star chart. Aircraft get a
top-down plan view with range rings, because at 11 km altitude a plane 50 km away
sits only 12 degrees above the horizon and a polar plot would squash almost all
traffic into the outer rim.

Tap any blip for details. Swipe left/right between screens, up/down to zoom.
Long-press to filter satellites by category, or to flip the aircraft screen into
a sky view when you want to know where to actually look up.

Everything is computed on the ESP32 from raw positions: no server, no app.

## What it shows

**Satellites** — via the [N2YO](https://www.n2yo.com/api/) "what's above me" API.
Categories are fetched individually and rotated (Starlink, GPS, weather, space
stations, the brightest naked-eye objects, and 15 more), so the display shows
what you choose rather than the whole 28,000-object catalogue. Near the equator
the geostationary belt passes almost overhead, which gives a permanent band of
satellites near the centre of the disc.

**Aircraft** — via community ADS-B networks, with automatic failover between
adsb.fi, airplanes.live and adsb.lol. Blips are triangles rotated to their actual
heading and coloured by altitude. Tap one and it resolves the **airline and the
route** — "Etihad Airways, Abu Dhabi → Trivandrum" — from
[adsbdb](https://api.adsbdb.com), a free community route database.

Both feeds are dead-reckoned between polls, so blips glide rather than jump.

**Hardware:** Waveshare ESP32-S3-Touch-LCD-2.1 — 480x480 round ST7701 RGB LCD,
CST820 single-point capacitive touch, 16 MB flash, 8 MB OPI PSRAM. No other
components, no GPS, no SD card.

---

## Setup

### 1. Your settings

```sh
cp src/config/secrets_example.h src/config/secrets.h
```

Then edit `secrets.h` and set four things: your WiFi SSID and password, a free
[N2YO API key](https://www.n2yo.com/api/), and **your location** in decimal
degrees.

The location matters more than it looks — every azimuth, elevation, bearing and
range on screen is computed relative to it, and both APIs are queried around it.
Get it wrong and the display is confidently incorrect rather than obviously
broken. Right-click your spot in Google Maps to copy the coordinates.

`secrets.h` is gitignored. Your position lives there rather than in `config.h`
deliberately: a precise home location is personal data, and unlike an API key it
cannot be rotated once it has been published.

The aircraft feeds and the route database need no key at all.

### 2. Libraries

Install through the Arduino Library Manager:

| Library | Version used |
|---|---|
| `lvgl` | 8.3.10 — **v9 will not compile**, the draw API differs |
| `ArduinoJson` | 7.x — v6's `BasicJsonDocument` idiom is not used |

The JPEG decoder for album art is `esp_jpeg`, which ships with arduino-esp32
3.x and is already linked — nothing to install.

#### `lv_conf.h` — one edit outside this repo, and it is not optional

LVGL's config lives in the library folder, so it cannot be committed here. In
`Arduino/libraries/lvgl/src/lv_conf.h`, put LVGL's 64 KB heap in **PSRAM**:

```c
#if LV_MEM_ADR == 0
    #define LV_MEM_POOL_INCLUDE <esp_heap_caps.h>
    #define LV_MEM_POOL_ALLOC(size) heap_caps_malloc((size), MALLOC_CAP_SPIRAM)
#endif
```

By default that pool is a static array in internal DRAM — 64 KB of the 320 KB
this chip has, and the single largest consumer in the build. That matters
because **every TLS handshake needs two contiguous 16 KB blocks**, and without
this change the largest free block falls to ~13 KB under load, at which point
HTTPS requests cannot allocate at all and fail in ways that look like anything
but memory pressure.

Measured, on this project:

| | internal free | largest block |
|---|---|---|
| pool in DRAM (default) | 36–82 KB | **13 KB** |
| pool in PSRAM | 90–146 KB | **49 KB** |

The trade is that LVGL's render temporaries (circle anti-aliasing masks, the
layer buffer) then live on the same PSRAM bus the RGB panel scans out of. At
this project's 5–7 Hz redraw rate that measured clean with no flicker — but it
is the first thing to revert if the panel ever misbehaves.

### 3. Build & flash

Arduino requires the sketch folder to be named after the `.ino`, so clone into a
folder called `LVGL_Arduino` rather than the default repo name:

```sh
git clone https://github.com/the5techies/esp32-sky-radar.git LVGL_Arduino
cd LVGL_Arduino
cp src/config/secrets_example.h src/config/secrets.h   # then edit it

arduino-cli compile \
  --fqbn esp32:esp32:waveshare_esp32_s3_touch_lcd_21 \
  -u -p COM7 ..\LVGL_Arduino
```

The board definition already defaults to what is needed: `PSRAM=enabled`,
`PartitionScheme=app3M_fat9M_16MB` (3 MB app + 9.9 MB FATFS), `LoopCore=1`.

Roughly 46% of the 3 MB app partition is used.

### Serial console — the CDC setting depends on which USB path enumerates

This board can come up on **either** of two USB interfaces, and they need
opposite `USB CDC On Boot` settings. Getting it wrong gives you a COM port that
opens successfully and then stays **completely silent** — nothing errors, so it
looks like a hung sketch.

| Port shows as | It is | Needs |
|---|---|---|
| `Serial Port (USB)`, board `Unknown` | UART0 bridge | `CDCOnBoot=default` (disabled) |
| `Serial Port (USB)`, board `ESP32 Family Device` | native USB-Serial-JTAG | `CDCOnBoot=cdc` (enabled) |

Diagnose it in one step: **if you see ROM boot messages and `printf()` output but
no `Serial.println()` output**, you are on native USB with CDC disabled — `Serial`
is going to the UART0 pins and nowhere you can see. Reflash with `CDCOnBoot=cdc`.

```sh
# native USB (COM7 here, "ESP32 Family Device")
arduino-cli compile --fqbn esp32:esp32:waveshare_esp32_s3_touch_lcd_21:CDCOnBoot=cdc -u -p COM7 LVGL_Arduino
```

The port number is not stable across replugs — it moved from COM10 to COM7
mid-project. Always check `arduino-cli board list` first.

Reading the console, including the boot banner (pulse RTS to reset first, since
RTS drives EN):

```powershell
$p = New-Object System.IO.Ports.SerialPort COM10,115200,None,8,one
$p.ReadTimeout = 1500
$p.Open()
$p.RtsEnable = $true; Start-Sleep -Milliseconds 200; $p.RtsEnable = $false
while ($true) { try { Write-Output $p.ReadLine() } catch { } }
```

`arduino-cli monitor` does not reset the board, so it misses everything printed
before you attach. A `[mem:beat]` heartbeat prints every 10 s so a late attach
still shows the device is alive.

---

## Controls

| Gesture | Satellite screen | Aircraft screen |
|---|---|---|
| Swipe left / right | switch screens | switch screens |
| Swipe up / down | elevation floor 20/30/45/60° | range 100/200/330/465 km |
| Tap a blip | details | details + airline + route |
| Tap empty sky | dismiss | dismiss |
| **Long press** | category filter | toggle plan ↔ sky view |
| Tap the title | restart the LCD panel (recovery) |

Gestures are classified in one place, on release, by distance and hold time —
`screen_manager.cpp`. LVGL's own `LV_EVENT_GESTURE` is deliberately not used;
see the touch section below for why.

## Configuration

| File | Purpose |
|---|---|
| `src/config/config.h` | Poll intervals, zoom steps, capacities, colours, thresholds. Committed. |
| `src/config/secrets.h` | WiFi, API key, **and your location**. Gitignored — never commit. |
| `src/config/secrets_example.h` | Template. Copy to `secrets.h`. |
| `src/config/sat_categories.h` | The 20 selectable N2YO categories and their display grouping. |
| `src/config/adsb_providers.h` | The aircraft provider failover chain. |

`config.h` fails the build with `#error` if `secrets.h` is missing any value, so
a fresh clone stops with a clear message rather than misbehaving at runtime.

There is **no GPS** on this hardware and the device never moves, so the fixed
coordinate is the single source of truth for every projection, the aircraft
query radius, and the satellite fetch.

---

## Data sources

Both APIs filter by location server-side, so we never download a global dataset.
We fetch **wide once** and zoom purely client-side, making zoom instant and free.

```
Aircraft — airplanes.live, no key, 1 req/s
  GET https://api.airplanes.live/v2/point/{lat}/{lon}/{radius_nm}
  radius in NAUTICAL MILES, max 250. Returns dst/dir precomputed.

Satellites — N2YO, free key, 100 'above' calls/hour
  GET https://api.n2yo.com/rest/v1/satellite/above/{lat}/{lon}/{alt_m}/{search_radius}/{cat}/&apiKey=KEY
  search_radius is DEGREES FROM ZENITH = (90 - minimum_elevation).
  Returns only satlat/satlng/satalt — no az/el. We compute those.
```

### Why one category per call

The obvious approach is `category=0` ("everything") in a single call. Measured
against the live API from this location at `search_radius=70`:

| Request | Objects | Payload |
|---|---|---|
| `category=0` | 2469 | **272 KB** |
| 10 named categories | ~130 | **18 KB** |

About half of the `category=0` response is orbital debris and spent rocket
bodies that the display hides anyway. Worse, a 272 KB transfer over a weak link
took 23+ seconds, which **tripped the task watchdog and put the board into a
reboot loop**.

So we request one named category per call and rotate through the enabled set,
one call every `SAT_CALL_SPACING_MS` (45 s = 80 calls/hour, inside the free
key's 100/hour limit). Every transfer is now a few KB.

Two bonuses: categories become **accurate**, so Brightest / Amateur / Military
work — none of them are detectable from a satellite's name, which the previous
client-side matching depended on. And a dropped connection costs one small
retry instead of restarting a 272 KB download.

The tradeoff: toggling a category needs a refetch rather than being instant, and
N enabled categories means each refreshes every N x 45 s. Fewer categories =
fresher data.

Categories are defined in `src/config/sat_categories.h`.

### Data hazards found in the live API

- **Corrupt altitudes.** Objects with broken TLEs return absurd values — one
  debris object reported `5.8e14 km`, and 22 such objects appeared in a single
  response. Anything outside `SAT_ALT_MIN_KM`..`SAT_ALT_MAX_KM` is discarded.
- **Empty categories are normal**, not an error: `satcount: 0` just means
  nothing from that group is overhead right now.

---

## Architecture

```
core 1  loopTask     LVGL ONLY. No lv_* call may happen on any other task.
core 0  sensor_task  IMU / RTC / battery, 10 Hz
core 0  net_task     WiFi + HTTPS + JSON (phase 2)
```

Data crosses cores via a **double buffer with a mutex held only for the index
flip** — the network task parses into the back buffer with no lock held, then
swaps in microseconds. Aircraft and satellites have separate buffers so a slow
satellite fetch never stalls the plane screen.

Aircraft use a **plan view** rather than a polar sky view for a concrete reason:
an airliner at 11 km sitting 50 km away is only 12° above the horizon, so a
polar plot would smear ~93% of the traffic into the outer 15% of the disc.
The self-test prints this case on every boot.

Rendering is a **single custom `LV_EVENT_DRAW_MAIN` handler** on one full-screen
object, drawing rings, compass and every blip in one pass. One `lv_obj` per blip
would invalidate two areas per moved blip, blow past `LV_INV_BUF_SIZE` (32), and
make LVGL redraw the whole screen anyway — full-screen cost *plus* per-object
layout and style resolution.

### Touch — why LVGL's gesture events are not used

The CST820 driver as shipped has three compounding defects, all fixed here and
all worth knowing about if you use this board:

1. `Touch_Read_Data()` left `buf[6]` **uninitialised** and ignored the I²C
   return code. `I2C_Read_Touch` returns early on a bus error *without touching
   the buffer*, so a failed read tested stack garbage and could inject a phantom
   press at coordinates like (3855, 3855).
2. It only wrote coordinates when a point was reported and **never cleared state
   on no-touch**, so the LVGL callback compensated by zeroing everything after
   *every* poll. Press state therefore survived only if a successful I²C read
   landed inside each ~30 ms LVGL period.
3. `Wire` was shared with the core-0 sensor task **with no mutex**, actively
   causing those failed reads at 10 Hz.

Net effect: LVGL saw press → release → press → release instead of one continuous
press, so `LV_EVENT_GESTURE` never fired and swipes were impossible.

The fix is a **latch**: only a successful read may change the reported state, and
a failed read holds the previous one. Plus an I²C mutex and a properly guarded
read. Gesture classification then happens in one place on release, keyed on
distance and hold time, so a swipe can never also fire a tap.

Note `I2C_Read`/`I2C_Write` return **0 on success** despite being declared
`bool` — inverted, but load-bearing, because `RTC_PCF85063.cpp` assigns the
result to an `esp_err_t` and tests `!= ESP_OK`.

---

## Measured baseline

On hardware, with WiFi and TLS running:

| | |
|---|---|
| Free internal RAM, idle | **125 KB** (largest block 83 KB) |
| Free internal during a TLS handshake | ~75 KB (largest block ~30 KB) |
| Free PSRAM | ~7166 KB of 8192 KB |
| Sketch | ~1474 KB of 3072 KB (46%) |
| net_task stack headroom | 11.5 KB of 16 KB |
| Satellite fetch | 0.4–9 KB, 2–4 s per category |
| Aircraft fetch | 5–13 KB, ~1.6 s, every 10 s |
| Framebuffer flush | 40–46 µs (pointer swap) |

### Internal RAM is the binding constraint

Not PSRAM — there are 7 MB of that spare. The lever is `LVGL_BUF_LEN` in
`src/drivers/LVGL_Driver.h`.

At the original `/10` (2 x 46 KB of DMA RAM) there was only **46 KB free with a
30 KB largest block** once WiFi was up, and every TLS handshake failed with:

```
[http] mbedtls -32512: SSL - Memory allocation failed
```

At `/20` (2 x 23 KB) we hand back 46 KB, and handshakes succeed. Note that the
buffer size is used in **three** places in `LVGL_Driver.cpp/.h` — the two
`heap_caps_aligned_alloc` calls and `lv_disp_draw_buf_init`. They originally
hardcoded `/10` independently of the constant, so changing the constant alone
did nothing.

Do **not** move draw buffers to PSRAM; they are the DMA source for
`esp_lcd_panel_draw_bitmap`.

### Display artefacts — the settled configuration, and why

Getting a stable image took a long time because there were **two independent
problems** with identical-looking symptoms. Both are fixed. The values below are
load-bearing; changing one in isolation brings an artefact back.

| Setting | Value | Do not change without reading |
|---|---|---|
| `ESP_PANEL_LCD_RGB_TIMING_FREQ_HZ` | **12 MHz** | fixes HSYNC/VSYNC line artefacts |
| `UI_REFRESH_MS` | **200** (5 Hz) | fixes flicker |
| `ESP_PANEL_LCD_RGB_FRAME_BUF_NUM` | **2** | with `full_refresh = 1` |
| `disp_drv.full_refresh` | **1** | coupled to the line above |
| `ESP_PANEL_LCD_RGB_BOUNCE_BUF_LINES` | **10** | 20 breaks frame sync |
| `flags.bb_invalidate_cache` | **0** | 1 breaks frame sync |

**Problem 1 — flicker: LVGL was starving the panel.** In direct mode every
redraw writes the whole ~450 KB framebuffer into PSRAM, the same bus the panel
scans out of. At 10 Hz that is 4.5 MB/s of writes on top of 32 MB/s of reads.
Proven by dropping the redraw rate to 2 Hz with nothing else changed — the
flicker vanished. Settled at 5 Hz, which is smooth (aircraft cross the disc at
well under a pixel per second) and leaves headroom.

**Problem 2 — HSYNC/VSYNC lines: the pixel clock was too fast.** This survived
every bandwidth fix, so it was panel timing rather than contention. 16 → 12 MHz
cuts scanout to 24 MB/s *and* stretches each line from ~34 us to ~46 us, so the
10-line bounce buffer covers ~457 us instead of ~342 us — at no RAM cost.
Refresh falls 58.5 → 43.9 Hz, imperceptible here.

**Two things that made it worse — do not retry:**

- **Bounce buffer 10 → 20 lines.** The whole image shifted vertically: the panel
  lost frame sync outright. Fewer, larger refills apparently miss their deadline
  harder than many small ones on this controller.
- **`bb_invalidate_cache = 1`.** Same failure, tried alongside the above.

**Ruled out, with evidence — do not re-investigate:**

- `draw_bitmap` secretly copying the framebuffer. **Measured at 40–46 us**, which
  is a pointer swap; a 450 KB copy would be milliseconds. Re-measure by
  uncommenting `FLUSH_TIMING` in `LVGL_Driver.h`.
- Cross-core LVGL calls — there are no `lv_*` calls in `src/net/` or `src/core/`.
- Flash writes stalling the PSRAM cache — nothing writes flash at runtime.
- Task placement. `net_task` is already on core 0 and LVGL alone on core 1.
  **Separate cores do not mean separate memory bandwidth**: both sit behind one
  PSRAM controller, so moving tasks changes *when* a consumer runs, never how
  much bus it uses. This is why the fixes that worked all *removed* PSRAM
  traffic rather than relocating it.

### PSRAM bandwidth vs the display — read this before adding PSRAM work

The RGB panel streams **~32 MB/s continuously out of PSRAM** (16 MHz pixel
clock x 2 bytes/px) straight from its two 460 KB framebuffers
(`fb_in_psram = true`). The bounce buffer is **10 lines** = 4800 px, which at
that pixel clock is only about **300 microseconds of tolerance**.

Starve the PSRAM bus for longer than that and the RGB FIFO underruns. The panel
then stays visibly skewed or torn **permanently** — it does not recover on its
own. This looks like a "vsync desync" and is easy to misattribute to whatever
happened to be running at the time.

Rules that follow from this:

- **Never do a large PSRAM memcpy in one go.** Use the chunked, yielding copy in
  `tracked_objects.cpp` (`psramCopyChunked`, `PSRAM_COPY_CHUNK_BYTES` = 4 KB
  ≈ 100 us). PSRAM-to-PSRAM costs a read *and* a write on the same bus.
- **Keep the ArduinoJson document in INTERNAL RAM, not PSRAM.** Parsing makes
  thousands of scattered small accesses over ~100 ms — sustained cache-miss
  traffic competing directly with scanout. Moving it to internal RAM also cut
  parse time from ~100 ms to 26–38 ms.
- **But release it immediately after reading** — `HttpJson_Release()`. The
  document shares internal RAM with mbedTLS, which needs ~30 KB *contiguous*
  per handshake. Holding the pool between fetches drove free internal RAM down
  to **19 KB with a 7 KB largest block**; releasing it holds steady at **83 KB**.
- **Size arrays to measured reality, not worst case.** Every snapshot is in
  PSRAM, so smaller arrays mean shorter bursts.
- The raw HTTP receive buffer *can* stay in PSRAM: it is written in ~1.4 KB
  network-paced chunks and read back sequentially, which is cache-friendly.

**Recovery:** `LCD_RestartPanel()` wraps `esp_lcd_rgb_panel_restart()` and
re-synchronises the peripheral without disturbing LVGL. It is wired to a **tap
on the screen title** — a deliberate target that cannot be hit by accident and
does not collide with the sky disc's gestures.

Note: nothing in this firmware writes to FFat, SPIFFS, NVS or SD. If you see
display corruption, it is PSRAM bandwidth, not storage.

### The other trap: yield during long transfers

`HTTPClient::writeToStream()` and any tight read loop will starve the core-0
idle task, and the task watchdog then panics the chip mid-transfer:

```
E (35543) task_wdt: Aborting.
Rebooting...
```

The read loop in `http_json.cpp` calls `vTaskDelay(1)` every iteration for
exactly this reason. It also keeps draining after the socket closes, because
stopping at `!http.connected()` loses the tail and ArduinoJson then reports
`IncompleteInput`.

---

## Self-test

`SKY_MATH_SELFTEST` in `LVGL_Arduino.ino` prints hand-checkable coordinate cases
at boot and reports PASS/FAIL. Validate the maths on the console before trusting
anything on screen — debugging a wrong `atan2` through a radar display is
miserable. Comment out the define once you trust it.
