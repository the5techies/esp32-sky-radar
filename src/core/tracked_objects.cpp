/******************************************************************
 *  Sky Radar - the object store
 *  File: src/core/tracked_objects.cpp
 ******************************************************************/

#include "tracked_objects.h"
#include "sky_math.h"

#include <Arduino.h>
#include <string.h>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

static SatSnapshot      *snap[2]   = { nullptr, nullptr };
static SatSnapshot      *working   = nullptr;   // net_task private
static volatile uint8_t  front     = 0;
static SemaphoreHandle_t sat_mutex = nullptr;
static bool              published = false;

/*  PSRAM-to-PSRAM copy, broken into chunks with a yield between each.
 *
 *  The display streams ~32 MB/s out of its PSRAM framebuffers and its
 *  bounce buffer holds only 10 lines - roughly 300 us of slack. A single
 *  large memcpy saturates the PSRAM bus for longer than that, the RGB
 *  FIFO underruns, and the panel stays out of sync until it is
 *  restarted. Yielding between chunks hands the bus back regularly.
 *
 *  Both operands here are in PSRAM, so each byte costs a read AND a
 *  write on the same bus - hence the deliberately small chunk.          */
static void psramCopyChunked(void *dst, const void *src, size_t bytes) {
    uint8_t       *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;

    while (bytes) {
        size_t n = bytes > PSRAM_COPY_CHUNK_BYTES ? PSRAM_COPY_CHUNK_BYTES : bytes;
        memcpy(d, s, n);
        d += n; s += n; bytes -= n;
        if (bytes) taskYIELD();
    }
}

static AcSnapshot       *ac_snap[2]  = { nullptr, nullptr };
static volatile uint8_t  ac_front    = 0;
static SemaphoreHandle_t ac_mutex    = nullptr;
static bool              ac_published = false;

bool Store_Init(void) {
    for (int i = 0; i < 2; i++) {
        snap[i] = (SatSnapshot *)heap_caps_calloc(
                      1, sizeof(SatSnapshot), MALLOC_CAP_SPIRAM);
        if (!snap[i]) { Serial.printf("[store] snapshot %d alloc failed\n", i); return false; }
    }
    working = (SatSnapshot *)heap_caps_calloc(1, sizeof(SatSnapshot), MALLOC_CAP_SPIRAM);
    if (!working) { Serial.println("[store] working set alloc failed"); return false; }

    for (int i = 0; i < 2; i++) {
        ac_snap[i] = (AcSnapshot *)heap_caps_calloc(
                         1, sizeof(AcSnapshot), MALLOC_CAP_SPIRAM);
        if (!ac_snap[i]) { Serial.printf("[store] ac snapshot %d alloc failed\n", i); return false; }
    }

    sat_mutex = xSemaphoreCreateMutex();
    ac_mutex  = xSemaphoreCreateMutex();
    if (!sat_mutex || !ac_mutex) { Serial.println("[store] mutex create failed"); return false; }

    Serial.printf("[store] sats 3 x %u KB (%u slots, %d cats), "
                  "aircraft 2 x %u KB (%u slots) - all PSRAM\n",
                  (unsigned)(sizeof(SatSnapshot) / 1024),
                  (unsigned)MAX_SATELLITES, SAT_CATEGORY_COUNT,
                  (unsigned)(sizeof(AcSnapshot) / 1024),
                  (unsigned)MAX_AIRCRAFT);
    return true;
}

uint16_t Store_WorkingCount(void) { return working ? working->count : 0; }

/* ---- per-category merge ---------------------------------------- */

void Store_MergeBegin(uint8_t cat_index) {
    if (!working) return;

    // Drop this category's existing entries, keeping every other
    // category's data intact. (Deriving motion rates from consecutive
    // samples is phase 6; for now has_rate stays false and blips hold
    // position between polls rather than guessing.)
    uint16_t w = 0;
    for (uint16_t i = 0; i < working->count; i++) {
        if (working->sat[i].cat_index == cat_index) continue;
        if (w != i) working->sat[w] = working->sat[i];
        w++;
    }
    working->count = w;
}

bool Store_MergeAdd(const Satellite *s) {
    if (!working || working->count >= MAX_SATELLITES) return false;
    working->sat[working->count++] = *s;
    return true;
}

void Store_PruneToMask(uint32_t keep_mask) {
    if (!working) return;

    uint16_t w = 0;
    for (uint16_t i = 0; i < working->count; i++) {
        uint8_t c = working->sat[i].cat_index;
        if (c < SAT_CATEGORY_COUNT && !(keep_mask & (1UL << c))) continue;
        if (w != i) working->sat[w] = working->sat[i];
        w++;
    }

    if (w == working->count) return;      // nothing dropped, nothing to publish

    Serial.printf("[store] pruned %u satellites from disabled categories\n",
                  (unsigned)(working->count - w));
    working->count = w;

    // Reuse the normal publish path so the recount and buffer flip stay
    // in one place. The category index is only used to stamp freshness,
    // and pruning does not make any category fresher - pass an invalid
    // index so no timestamp is touched.
    Store_MergeCommit(0xFF);
}

void Store_MergeCommit(uint8_t cat_index) {
    if (!working) return;

    uint32_t now = millis();
    // 0xFF means "no category got fresher" - used by Store_PruneToMask.
    if (cat_index < SAT_CATEGORY_COUNT) working->updated_ms[cat_index] = now;
    working->fetch_ms = now;
    working->ok = true;

    memset(working->per_category, 0, sizeof(working->per_category));
    for (uint16_t i = 0; i < working->count; i++) {
        uint8_t c = working->sat[i].cat_index;
        if (c < SAT_CATEGORY_COUNT) working->per_category[c]++;
    }

    // Copy into the back buffer with no lock held, then flip.
    uint8_t f;
    xSemaphoreTake(sat_mutex, portMAX_DELAY);
    f = front;
    xSemaphoreGive(sat_mutex);

    SatSnapshot *back = snap[1 - f];

    // Copy only the populated prefix of the array, then the metadata
    // explicitly. A single truncated memcpy of the whole struct would
    // silently skip count/per_category/updated_ms, because those live
    // AFTER the array in the layout.
    //
    // Chunked and yielding: this runs with no lock held, so a longer
    // wall-clock copy costs nothing, and it keeps the PSRAM bus free for
    // the display between chunks.
    psramCopyChunked(back->sat, working->sat, sizeof(Satellite) * working->count);
    back->count = working->count;
    memcpy(back->per_category, working->per_category, sizeof(back->per_category));
    memcpy(back->updated_ms,   working->updated_ms,   sizeof(back->updated_ms));
    back->fetch_ms = working->fetch_ms;
    back->ok       = working->ok;

    xSemaphoreTake(sat_mutex, portMAX_DELAY);
    front = 1 - f;
    published = true;
    xSemaphoreGive(sat_mutex);
}

/* ---- consumer ---------------------------------------------------- */

const SatSnapshot *Store_LockSats(void) {
    xSemaphoreTake(sat_mutex, portMAX_DELAY);
    return snap[front];
}

void Store_UnlockSats(void) {
    xSemaphoreGive(sat_mutex);
}

uint32_t Store_SatAgeMs(void) {
    if (!published) return UINT32_MAX;
    uint32_t t;
    xSemaphoreTake(sat_mutex, portMAX_DELAY);
    t = snap[front]->fetch_ms;
    xSemaphoreGive(sat_mutex);
    return millis() - t;
}

const char *Store_CategoryName(uint8_t cat_index) {
    if (cat_index >= SAT_CATEGORY_COUNT) return "?";
    return SAT_CATEGORIES[cat_index].name;
}

/* ---- aircraft ---------------------------------------------------- */

AcSnapshot *Store_AcBackBuffer(void) {
    uint8_t f;
    xSemaphoreTake(ac_mutex, portMAX_DELAY);
    f = ac_front;
    xSemaphoreGive(ac_mutex);
    return ac_snap[1 - f];
}

void Store_PublishAc(uint16_t reported) {
    uint8_t f;
    xSemaphoreTake(ac_mutex, portMAX_DELAY);
    f = ac_front;
    xSemaphoreGive(ac_mutex);

    AcSnapshot *back = ac_snap[1 - f];
    back->reported = reported;
    back->fetch_ms = millis();
    back->ok       = true;

    xSemaphoreTake(ac_mutex, portMAX_DELAY);
    ac_front     = 1 - f;
    ac_published = true;
    xSemaphoreGive(ac_mutex);
}

const AcSnapshot *Store_LockAc(void) {
    xSemaphoreTake(ac_mutex, portMAX_DELAY);
    return ac_snap[ac_front];
}

void Store_UnlockAc(void) {
    xSemaphoreGive(ac_mutex);
}

uint32_t Store_AcAgeMs(void) {
    if (!ac_published) return UINT32_MAX;
    uint32_t t;
    xSemaphoreTake(ac_mutex, portMAX_DELAY);
    t = ac_snap[ac_front]->fetch_ms;
    xSemaphoreGive(ac_mutex);
    return millis() - t;
}

/*  Callsign prefix -> airline.
 *
 *  adsb.lol returns neither `desc` nor `ownOp` (verified: 0/24 aircraft
 *  had them), so without this table the detail panel could only show a
 *  raw callsign. The ICAO 3-letter operator prefix is the first three
 *  characters of the callsign. Weighted towards carriers that actually
 *  appear over Kerala, with the common long-haul traffic added.
 */
struct AirlineDef { const char *icao; const char *name; };

static const AirlineDef AIRLINES[] = {
    // Indian carriers
    { "AIC", "Air India"      }, { "IGO", "IndiGo"        },
    { "AXB", "Air India Exp"  }, { "IAD", "Air India Exp" },
    { "AKJ", "Akasa Air"      }, { "SEJ", "SpiceJet"      },
    { "VTI", "Vistara"        }, { "LLR", "Alliance Air"  },
    { "IGU", "IndiGo"         }, { "STY", "Star Air"      },
    // Gulf - heavy traffic on this route
    { "UAE", "Emirates"       }, { "QTR", "Qatar Airways" },
    { "ETD", "Etihad"         }, { "ABY", "Air Arabia"    },
    { "OMA", "Oman Air"       }, { "KAC", "Kuwait Airways"},
    { "SVA", "Saudia"         }, { "FDB", "flydubai"      },
    { "GFA", "Gulf Air"       }, { "ADY", "Air Arabia ADY"},
    // Asia / long haul
    { "SIA", "Singapore Air"  }, { "THY", "Turkish"       },
    { "MAS", "Malaysia Air"   }, { "SLM", "SriLankan"     },
    { "CPA", "Cathay Pacific" }, { "THA", "Thai Airways"  },
    { "BBC", "Biman"          }, { "ETH", "Ethiopian"     },
    { "QFA", "Qantas"         }, { "BAW", "British Airways"},
    { "DLH", "Lufthansa"      }, { "AFR", "Air France"    },
    { "KLM", "KLM"            }, { "SWR", "Swiss"         },
    // Cargo
    { "FDX", "FedEx"          }, { "UPS", "UPS"           },
    { "GTI", "Atlas Air"      }, { "BOX", "AeroLogic"     },
};

#define AIRLINE_COUNT ((int)(sizeof(AIRLINES) / sizeof(AIRLINES[0])))

const char *Store_AirlineFromCallsign(const char *callsign) {
    if (!callsign || strlen(callsign) < 3) return "";
    for (int i = 0; i < AIRLINE_COUNT; i++) {
        if (strncmp(callsign, AIRLINES[i].icao, 3) == 0) return AIRLINES[i].name;
    }
    return "";
}
