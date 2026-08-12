/******************************************************************
 *  Sky Radar - Memory / resource reporting
 *  File: src/core/mem_report.cpp
 ******************************************************************/

#include "mem_report.h"
#include <esp_heap_caps.h>

size_t Mem_FreeInternal(void) {
    return heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
}

static void printKB(const char *label, size_t bytes) {
    Serial.printf("  %-26s %8u B  (%6.1f KB)\n", label, (unsigned)bytes, bytes / 1024.0f);
}

void Mem_Report(const char *tag) {
    Serial.printf("\n===== MEMORY BASELINE [%s] =====\n", tag);

    Serial.println("-- Internal RAM (the scarce resource) --");
    printKB("free internal",        heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    printKB("largest internal blk", heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
    printKB("free DMA-capable",     heap_caps_get_free_size(MALLOC_CAP_DMA));
    printKB("largest DMA blk",      heap_caps_get_largest_free_block(MALLOC_CAP_DMA));
    printKB("min free ever (int)",  heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));

    Serial.println("-- PSRAM --");
    size_t psram_total = ESP.getPsramSize();
    if (psram_total == 0) {
        Serial.println("  *** PSRAM NOT DETECTED ***");
        Serial.println("  Check Arduino IDE: Tools > PSRAM > \"OPI PSRAM\"");
    } else {
        printKB("total PSRAM", psram_total);
        printKB("free PSRAM",  ESP.getFreePsram());
        printKB("largest PSRAM blk", heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
    }

    Serial.println("-- Flash --");
    printKB("sketch size",       ESP.getSketchSize());
    printKB("free sketch space", ESP.getFreeSketchSpace());
    printKB("flash chip size",   ESP.getFlashChipSize());

    Serial.printf("-- CPU: %u MHz, %u core(s) --\n",
                  (unsigned)ESP.getCpuFreqMHz(), (unsigned)ESP.getChipCores());
    Serial.println("=========================================\n");
}

void Mem_ReportBrief(const char *tag) {
    Serial.printf("[mem:%s] internal=%uK (largest %uK)  psram=%uK\n",
                  tag,
                  (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
                  (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024),
                  (unsigned)(ESP.getFreePsram() / 1024));
}
