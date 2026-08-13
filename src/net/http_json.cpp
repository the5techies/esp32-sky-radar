/******************************************************************
 *  Sky Radar - shared HTTPS + JSON plumbing
 *  File: src/net/http_json.cpp
 ******************************************************************/

#include "http_json.h"
#include "ca_certs.h"
#include "../config/config.h"
#include "../core/mem_report.h"

#include <Arduino.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <esp_heap_caps.h>
#include <string.h>

/* ---- where the JSON document lives ------------------------------ *
 *  DELIBERATELY INTERNAL RAM, not PSRAM.
 *
 *  The RGB panel streams ~32 MB/s continuously out of its PSRAM
 *  framebuffers (16 MHz pclk x 2 B/px), and the bounce buffer is only
 *  10 lines - about 300 us of tolerance. Exceed that and the panel's
 *  FIFO underruns and stays desynced until it is restarted.
 *
 *  ArduinoJson makes thousands of small scattered accesses while
 *  parsing, spread over ~100 ms. In PSRAM that is sustained cache-miss
 *  traffic competing directly with scanout, and it was the main cause
 *  of the display corruption.
 *
 *  This is affordable because of the ORDER OF OPERATIONS: HttpJson_Get
 *  calls http.end() before returning, so mbedTLS's ~45 KB is already
 *  released by the time HttpJson_Parse runs. Measured document size is
 *  only ~8-10 KB (the biggest response, Starlink, is 9.4 KB of JSON
 *  reduced to 5 fields), so the default internal allocator is fine.
 *
 *  The raw receive buffer STAYS in PSRAM: it is written in ~1.4 KB
 *  network-paced chunks and read back sequentially, which is
 *  cache-friendly and does not starve the panel.                      */
static JsonDocument *doc = nullptr;

static char   *buf      = nullptr;
static size_t  buf_size = 0;
static size_t  body_len = 0;

bool HttpJson_Init(size_t buffer_bytes) {
    if (buf) return true;

    buf = (char *)heap_caps_malloc(buffer_bytes, MALLOC_CAP_SPIRAM);
    if (!buf) {
        Serial.printf("[http] FAILED to allocate %u B of PSRAM\n",
                      (unsigned)buffer_bytes);
        return false;
    }
    buf_size = buffer_bytes;
    buf[0]   = '\0';

    // Default allocator = internal RAM. See the note above: this is
    // deliberate, to keep parse traffic off the PSRAM bus the display
    // is streaming from.
    doc = new (std::nothrow) JsonDocument();
    if (!doc) {
        Serial.println("[http] FAILED to allocate JsonDocument");
        return false;
    }

    Serial.printf("[http] recv buffer %u KB in PSRAM, JSON doc in internal RAM\n",
                  (unsigned)(buffer_bytes / 1024));
    return true;
}

const char   *HttpJson_Body(void)       { return buf ? buf : ""; }
size_t        HttpJson_BodyLen(void)    { return body_len; }
size_t        HttpJson_BufferSize(void) { return buf_size; }
JsonDocument &HttpJson_Doc(void)        { return *doc; }

HttpResult HttpJson_Get(const char *url) {
    return HttpJson_Request("GET", url, nullptr, 0, nullptr, 0, nullptr);
}

HttpResult HttpJson_Request(const char *method, const char *url,
                            const HttpHeader *headers, int n_headers,
                            const char *body, size_t body_len_in,
                            const char *content_type) {
    HttpResult r = { 0, 0, 0, false };
    uint32_t   t0 = millis();
    body_len = 0;
    if (buf) buf[0] = '\0';

    if (!buf) { r.status = -100; return r; }

    // Constructed and destroyed per request so mbedTLS's ~40 KB of
    // internal record buffers are handed back between polls. Keeping a
    // session object alive would hold that RAM permanently, and
    // internal RAM is the scarce resource on this board.
    WiFiClientSecure client;
    // Both roots - our hosts split across Let's Encrypt and Google Trust.
    // See ca_certs.h; a missing root fails silently as "no data".
    client.setCACert(CA_BUNDLE);
    client.setTimeout(HTTP_TIMEOUT_MS / 1000);

    HTTPClient http;
    http.setTimeout(HTTP_TIMEOUT_MS);
    http.setConnectTimeout(HTTP_TIMEOUT_MS);
    http.setReuse(false);
    http.useHTTP10(true);   // avoids chunked-transfer handling entirely

    if (!http.begin(client, url)) {
        r.status = -101;
        r.fetch_ms = millis() - t0;
        return r;
    }

    for (int i = 0; i < n_headers; i++) {
        http.addHeader(headers[i].name, headers[i].value);
    }
    if (content_type) http.addHeader("Content-Type", content_type);

    /*  Content-Length: 0 on a bodyless PUT/POST/DELETE.
     *
     *  ESP32's HTTPClient omits the header entirely when the payload size
     *  is 0, and Spotify answers such a request with 411 Length Required -
     *  so play, pause, volume, seek, shuffle and repeat ALL failed while
     *  the GET-based reads worked perfectly. RFC 9110 agrees with Spotify
     *  here: a request with no body still needs a declared length.
     *
     *  GET is excluded because a Content-Length on a GET makes some
     *  servers expect a body and hang waiting for it.                   */
    if (strcmp(method, "GET") != 0 && (!body || body_len_in == 0)) {
        http.addHeader("Content-Length", "0");
    }

    int code = http.sendRequest(method,
                                (uint8_t *)(body ? body : ""),
                                body ? body_len_in : 0);
    r.status = code;

    /*  204 No Content is a NORMAL Spotify response - it means either
     *  "command accepted" or "nothing is playing". There is no body to
     *  read, so return success and let the caller decide what it means.
     */
    if (code == 204) {
        http.end();
        r.fetch_ms = millis() - t0;
        return r;
    }

    if (code != HTTP_CODE_OK) {
        // A bare -1 from HTTPClient is almost always a failed TLS
        // handshake, and on this board that almost always means the
        // internal heap could not supply mbedTLS's buffers. Report both
        // so the cause is unambiguous.
        if (code < 0) {
            char err[128] = { 0 };
            int  tls = client.lastError(err, sizeof(err));
            Serial.printf("[http] transport error %d (%s)\n",
                          code, HTTPClient::errorToString(code).c_str());
            if (tls) Serial.printf("[http] mbedtls %d: %s\n", tls, err);
            Serial.printf("[http] internal heap: free %u B, largest block %u B\n",
                          (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                          (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
        }
        http.end();
        r.fetch_ms = millis() - t0;
        return r;
    }

    /* Drain the body ourselves, for two reasons that both bit us:
     *
     * 1. HTTPClient::writeToStream() blocks in a tight loop with no
     *    yield. On a ~280 KB payload that starves the core-0 idle task
     *    and the task watchdog reboots the board mid-transfer
     *    ("task_wdt: Aborting"). The vTaskDelay below is what keeps the
     *    watchdog fed.
     * 2. Stopping as soon as http.connected() goes false loses the tail,
     *    because the server closes the socket while bytes are still in
     *    the client buffer - the JSON then fails as IncompleteInput.
     *    So we keep draining after close, until a short quiet period.
     */
    int      expected = http.getSize();
    Stream  *stream   = http.getStreamPtr();

    /*  getStreamPtr() RETURNS NULL when the connection has already closed,
     *  and dereferencing it is a LoadProhibited panic. This was the "like
     *  crash".
     *
     *  Spotify answers PUT/DELETE /me/tracks with 200 and an EMPTY body,
     *  then closes the socket at once. Every other command returns 204,
     *  which is handled above and returns before ever reaching here - so
     *  play, pause, next, shuffle and repeat were all safe while like and
     *  unlike reset the board. Whether the close had landed by the time we
     *  asked for the stream was a race, which is why it was intermittent.
     *
     *  A 200 with no readable body is a perfectly good answer: report
     *  success with zero bytes and let the caller decide.               */
    if (!stream) {
        buf[0]     = '\0';
        body_len   = 0;
        r.bytes    = 0;
        r.fetch_ms = millis() - t0;
        http.end();
        return r;
    }

    size_t   written  = 0;
    uint32_t last_rx  = millis();
    size_t   next_log = 128 * 1024;

    for (;;) {
        size_t avail = stream->available();
        if (avail) {
            if (written + avail > buf_size - 1) {
                avail = (written < buf_size - 1) ? (buf_size - 1 - written) : 0;
                if (avail == 0) { r.truncated = true; break; }
            }
            int got = stream->readBytes(buf + written, avail);
            if (got > 0) {
                written += got;
                last_rx  = millis();
                if (written >= next_log) {
                    Serial.printf("[http] ... %u KB\n", (unsigned)(written / 1024));
                    next_log += 128 * 1024;
                }
            }
        }

        if (expected > 0 && written >= (size_t)expected) break;

        if (stream->available() == 0 && !http.connected()) {
            if (millis() - last_rx > 300) break;      // drained after close
        }
        if (millis() - last_rx > HTTP_STALL_MS) { r.status = -104; break; }
        if (millis() - t0      > HTTP_TIMEOUT_MS) { r.status = -105; break; }

        vTaskDelay(pdMS_TO_TICKS(1));   // yields to IDLE0, feeds the watchdog
    }

    buf[written] = '\0';
    body_len     = written;
    r.bytes      = written;

    if (r.truncated) {
        Serial.printf("[http] body exceeded the %u KB buffer\n",
                      (unsigned)(buf_size / 1024));
    } else if (r.status == -104) {
        Serial.printf("[http] stalled after %u B (expected %d)\n",
                      (unsigned)written, expected);
    } else if (r.status == -105) {
        Serial.printf("[http] timed out after %u B (expected %d)\n",
                      (unsigned)written, expected);
    } else if (expected > 0 && written != (size_t)expected) {
        Serial.printf("[http] short read: got %u B, expected %d\n",
                      (unsigned)written, expected);
        r.status = -103;
    }

    http.end();
    r.fetch_ms = millis() - t0;
    return r;
}

void HttpJson_Release(void) {
    if (!doc) return;
    doc->clear();
    // clear() alone keeps the pool's capacity, which is exactly the
    // internal RAM we need to hand back before the next TLS handshake.
    doc->shrinkToFit();
}

bool HttpJson_Parse(JsonDocument &filter) {
    if (!doc || body_len == 0) return false;

    doc->clear();
    uint32_t t0 = millis();

    DeserializationError err = deserializeJson(
        *doc, buf, body_len, DeserializationOption::Filter(filter));

    if (err) {
        Serial.printf("[http] JSON parse failed: %s\n", err.c_str());
        return false;
    }

    Serial.printf("[http] parsed %u B in %u ms\n",
                  (unsigned)body_len, (unsigned)(millis() - t0));
    return true;
}
