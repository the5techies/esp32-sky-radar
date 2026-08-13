/******************************************************************
 *  Sky Radar - shared HTTPS + JSON plumbing
 *  File: src/net/http_json.h
 *
 *  One HTTPS GET helper and one reusable PSRAM receive buffer, shared
 *  by every API client.
 *
 *  Design note - why we buffer instead of stream-parsing:
 *  The N2YO response is ~280 KB. Feeding ArduinoJson directly from a
 *  WiFiClientSecure means one virtual Stream::read() call per byte,
 *  which is painfully slow for a payload this size. We have 7 MB of
 *  PSRAM doing nothing, so we read the whole body into a PSRAM buffer
 *  once and parse from memory. The buffer is allocated ONCE and reused
 *  to avoid PSRAM fragmentation over days of polling.
 *
 *  Called only from net_task (core 0).
 ******************************************************************/

#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <ArduinoJson.h>

// Allocate the shared PSRAM buffer. Call once at net_task startup.
// Returns false if PSRAM is unavailable or too fragmented.
bool HttpJson_Init(size_t buffer_bytes);

struct HttpResult {
    int      status;        // HTTP status, or negative on transport error
    size_t   bytes;         // body length received
    uint32_t fetch_ms;      // time spent on the request
    bool     truncated;     // body exceeded the buffer
};

// Blocking HTTPS GET. On success the body is NUL-terminated in the
// shared buffer, retrievable with HttpJson_Body().
HttpResult HttpJson_Get(const char *url);

struct HttpHeader { const char *name; const char *value; };

/*  General blocking HTTPS request - any method, extra headers, optional
 *  body. Needed for Spotify: bearer-token GETs, form-encoded POSTs for
 *  the token refresh, and PUT/POST/DELETE for playback control.
 *
 *  A 204 response is normal for several Spotify endpoints (a successful
 *  command, or "nothing is playing") and arrives with no body at all -
 *  check `status`, do not assume there is JSON to parse.
 */
HttpResult HttpJson_Request(const char *method, const char *url,
                            const HttpHeader *headers, int n_headers,
                            const char *body, size_t body_len,
                            const char *content_type);

const char *HttpJson_Body(void);
size_t      HttpJson_BodyLen(void);
size_t      HttpJson_BufferSize(void);

// The shared ArduinoJson document, backed by PSRAM. Reused between
// calls; each parse clears it first.
JsonDocument &HttpJson_Doc(void);

// Parse the buffered body into the shared document, applying `filter`
// so only the fields we care about are materialised. Returns true on
// success and logs the specific DeserializationError on failure.
bool HttpJson_Parse(JsonDocument &filter);

/*  Release the document's memory. CALL THIS as soon as the caller has
 *  finished reading the parsed data.
 *
 *  The document lives in internal RAM (see http_json.cpp for why), and
 *  internal RAM is the same scarce pool mbedTLS needs ~30 KB of
 *  CONTIGUOUS space from for the next handshake. Left holding its pool
 *  between fetches, free internal RAM was observed dipping to 19 KB with
 *  a 7 KB largest block - the same condition that previously produced
 *  "SSL - Memory allocation failed". Releasing here means the document
 *  only occupies internal RAM for the few ms between parse and readout. */
void HttpJson_Release(void);
