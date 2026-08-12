/******************************************************************
 *  Sky Radar - Boot / status screen
 *  File: src/screens/screen_boot.h
 *
 *  Early phases: this is the only screen. It doubles as the
 *  on-hardware test harness - it shows the fixed observer position and
 *  live memory, so the baseline is readable without a serial cable.
 *  Later phases keep it as the startup splash while WiFi connects.
 ******************************************************************/

#pragma once

#include <lvgl.h>

class ScreenBoot {
public:
    static ScreenBoot& getInstance();

    void show();
    void update();

private:
    ScreenBoot() = default;
    ScreenBoot(const ScreenBoot&) = delete;
    ScreenBoot& operator=(const ScreenBoot&) = delete;

    void build();

    lv_obj_t *screen     = nullptr;
    lv_obj_t *lbl_title  = nullptr;
    lv_obj_t *lbl_loc    = nullptr;
    lv_obj_t *lbl_alt    = nullptr;
    lv_obj_t *lbl_mem    = nullptr;
    lv_obj_t *lbl_hint   = nullptr;

    uint32_t last_update_ms = 0;
};
