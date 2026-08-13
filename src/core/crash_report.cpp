/******************************************************************
 *  Sky Radar - reset diagnostics
 *  File: src/core/crash_report.cpp
 ******************************************************************/

#include "crash_report.h"

#include <Arduino.h>
#include <esp_system.h>
#include <esp_heap_caps.h>
#include <string.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

/*  RTC_NOINIT_ATTR lives in RTC slow memory and is deliberately NOT
 *  zeroed by the startup code, so it survives a warm reset - panic,
 *  watchdog or ESP.restart() alike. It does NOT survive a power cycle,
 *  which is exactly the distinction we want: unplugging the board should
 *  not leave a stale "crash" report behind.                            */
#define CRASH_MAGIC 0x5A7EC0DEu

struct Breadcrumb {
    uint32_t magic;
    char     what[24];      // what the firmware was doing
    int32_t  detail;        // caller-defined (command type, index, ...)
    uint32_t free_internal; // bytes free at the time
    uint32_t largest_block; // largest contiguous block - the number that
                            // actually decides whether TLS can allocate
    /*  Stack headroom of the task that left the crumb, in BYTES.
     *
     *  Added because the heap explanation turned out to be wrong: the
     *  board still reset with 49 KB of largest free block, which rules
     *  out an allocation failure. A stack overflow is the other way to
     *  die silently here - it panics with "Stack canary watchpoint
     *  triggered", and that message goes down with the USB CDC port
     *  before it ever reaches the host.                                */
    uint32_t stack_free;
    uint32_t uptime_ms;
};

static RTC_NOINIT_ATTR Breadcrumb crumb;

static const char *resetReasonName(esp_reset_reason_t r) {
    switch (r) {
        case ESP_RST_POWERON:  return "POWERON (cold boot / power cycle)";
        case ESP_RST_EXT:      return "EXT (reset pin)";
        case ESP_RST_SW:       return "SW  <- our own ESP.restart()";
        case ESP_RST_PANIC:    return "PANIC  <- genuine exception";
        case ESP_RST_INT_WDT:  return "INT_WDT  <- interrupt watchdog";
        case ESP_RST_TASK_WDT: return "TASK_WDT  <- a task blocked too long";
        case ESP_RST_WDT:      return "WDT (other watchdog)";
        case ESP_RST_BROWNOUT: return "BROWNOUT  <- supply dipped";
        case ESP_RST_DEEPSLEEP:return "DEEPSLEEP";
        case ESP_RST_SDIO:     return "SDIO";
        default:               return "UNKNOWN";
    }
}

void Crash_ReportBoot(void) {
    esp_reset_reason_t r = esp_reset_reason();

    Serial.println("---- reset diagnostics ----------------------------");
    Serial.printf("  reset reason: %s\n", resetReasonName(r));

    // A cold boot leaves RTC_NOINIT full of garbage, so the magic word is
    // the only thing separating a real breadcrumb from noise.
    bool warm = (r != ESP_RST_POWERON && r != ESP_RST_DEEPSLEEP);
    if (warm && crumb.magic == CRASH_MAGIC) {
        crumb.what[sizeof(crumb.what) - 1] = '\0';
        Serial.printf("  last breadcrumb before the reset:\n");
        Serial.printf("      doing        : %s (detail %ld)\n",
                      crumb.what[0] ? crumb.what : "(unset)", (long)crumb.detail);
        Serial.printf("      internal free: %lu B\n", (unsigned long)crumb.free_internal);
        Serial.printf("      largest block: %lu B%s\n",
                      (unsigned long)crumb.largest_block,
                      crumb.largest_block < 16384
                          ? "   <-- BELOW the 16384 B a TLS handshake needs"
                          : "");
        Serial.printf("      stack free   : %lu B%s\n",
                      (unsigned long)crumb.stack_free,
                      crumb.stack_free < 1536
                          ? "   <-- NEARLY EXHAUSTED: this is a stack overflow"
                          : "");
        Serial.printf("      uptime       : %lu ms\n", (unsigned long)crumb.uptime_ms);
    } else if (warm) {
        Serial.println("  no breadcrumb (reset happened before one was written)");
    } else {
        Serial.println("  cold boot - no previous-run data expected");
    }
    Serial.println("---------------------------------------------------");

    // Arm a fresh one for this run.
    crumb.magic         = CRASH_MAGIC;
    crumb.what[0]       = '\0';
    crumb.detail        = 0;
    crumb.free_internal = 0;
    crumb.largest_block = 0;
    crumb.stack_free    = 0;
    crumb.uptime_ms     = 0;
}

void Crash_Mark(const char *what, int detail) {
    if (what) {
        strncpy(crumb.what, what, sizeof(crumb.what) - 1);
        crumb.what[sizeof(crumb.what) - 1] = '\0';
    }
    crumb.magic         = CRASH_MAGIC;
    crumb.detail        = detail;
    crumb.free_internal = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    crumb.largest_block = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
    // ESP-IDF reports this in BYTES already.
    crumb.stack_free    = uxTaskGetStackHighWaterMark(nullptr);
    crumb.uptime_ms     = millis();
}
