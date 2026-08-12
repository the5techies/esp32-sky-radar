/******************************************************************
 *  Sky Radar - Memory / resource reporting
 *  File: src/core/mem_report.h
 *
 *  Internal DMA-capable RAM is the binding constraint on this build:
 *  LVGL's draw buffers, LVGL's own 64 KB pool, WiFi/lwIP and mbedTLS
 *  all compete for it. PSRAM is plentiful (~7 MB free) and is not the
 *  worry. Every phase should print a baseline and be compared against
 *  the Phase 0 numbers.
 ******************************************************************/

#pragma once

#include <Arduino.h>

// Print a full resource snapshot to Serial, labelled with `tag`.
void Mem_Report(const char *tag);

// Compact one-line version for periodic logging (e.g. after each fetch).
void Mem_ReportBrief(const char *tag);

// Free internal (non-PSRAM) heap in bytes - the number that matters most.
size_t Mem_FreeInternal(void);
