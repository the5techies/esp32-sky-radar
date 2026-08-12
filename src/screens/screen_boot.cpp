/******************************************************************
 *  Sky Radar - Boot / status screen
 *  File: src/screens/screen_boot.cpp
 ******************************************************************/

#include "screen_boot.h"
#include "../drivers/BAT_Driver.h"
#include "../config/config.h"
#include "../core/mem_report.h"
#include "../core/observer.h"
#include "../core/tracked_objects.h"
#include "../net/net_task.h"

#include <esp_heap_caps.h>

ScreenBoot& ScreenBoot::getInstance() {
    static ScreenBoot instance;
    return instance;
}

void ScreenBoot::build() {
    screen = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(screen, lv_color_hex(0x05070D), 0);
    lv_obj_clear_flag(screen, LV_OBJ_FLAG_SCROLLABLE);

    // Ring at the sky-view radius. Lets us confirm the round panel is
    // centred and that SKY_R_PX leaves the margin we expect, before any
    // real radar drawing exists.
    lv_obj_t *ring = lv_arc_create(screen);
    lv_obj_set_size(ring, SKY_R_PX * 2, SKY_R_PX * 2);
    lv_obj_center(ring);
    lv_arc_set_bg_angles(ring, 0, 360);
    lv_arc_set_value(ring, 0);
    lv_obj_remove_style(ring, NULL, LV_PART_KNOB);
    lv_obj_clear_flag(ring, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_arc_color(ring, lv_color_hex(0x14304A), LV_PART_MAIN);
    lv_obj_set_style_arc_width(ring, 2, LV_PART_MAIN);
    lv_obj_set_style_arc_opa(ring, LV_OPA_60, LV_PART_MAIN);

    lbl_title = lv_label_create(screen);
    lv_label_set_text(lbl_title, "SKY RADAR");
    lv_obj_set_style_text_font(lbl_title, &lv_font_montserrat_36, 0);
    lv_obj_set_style_text_color(lbl_title, lv_color_hex(0x4FC3F7), 0);
    lv_obj_align(lbl_title, LV_ALIGN_CENTER, 0, -140);

    lv_obj_t *sub = lv_label_create(screen);
    lv_label_set_text(sub, "phase 1  -  config + maths");
    lv_obj_set_style_text_font(sub, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(sub, lv_color_hex(0x5A6B7A), 0);
    lv_obj_align(sub, LV_ALIGN_CENTER, 0, -102);

    // Fixed observer position - the single source of truth for every
    // projection on this device.
    ObserverPos o = Observer_Get();
    lbl_loc = lv_label_create(screen);
    lv_obj_set_style_text_font(lbl_loc, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(lbl_loc, lv_color_hex(0xE0E0E0), 0);
    lv_obj_set_style_text_align(lbl_loc, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text_fmt(lbl_loc, "%.5f N\n%.5f E", o.lat_deg, o.lon_deg);
    lv_obj_align(lbl_loc, LV_ALIGN_CENTER, 0, -40);

    lbl_alt = lv_label_create(screen);
    lv_obj_set_style_text_font(lbl_alt, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(lbl_alt, lv_color_hex(0x9E9E9E), 0);
    lv_obj_set_style_text_align(lbl_alt, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text_fmt(lbl_alt, "alt %.2f m", o.alt_m);
    lv_obj_align(lbl_alt, LV_ALIGN_CENTER, 0, 10);

    lbl_mem = lv_label_create(screen);
    lv_obj_set_style_text_font(lbl_mem, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(lbl_mem, lv_color_hex(0x81C784), 0);
    lv_obj_set_style_text_align(lbl_mem, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(lbl_mem, "");
    lv_obj_align(lbl_mem, LV_ALIGN_CENTER, 0, 70);

    lbl_hint = lv_label_create(screen);
    lv_obj_set_style_text_font(lbl_hint, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(lbl_hint, lv_color_hex(0x455A64), 0);
    lv_obj_set_style_text_align(lbl_hint, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(lbl_hint, LV_SYMBOL_WIFI "  connecting...");
    lv_obj_align(lbl_hint, LV_ALIGN_CENTER, 0, 135);
}

void ScreenBoot::show() {
    if (screen == nullptr) build();
    lv_scr_load(screen);
}

void ScreenBoot::update() {
    if (screen == nullptr) return;

    uint32_t now = millis();
    if (now - last_update_ms < 500) return;
    last_update_ms = now;

    lv_label_set_text_fmt(lbl_mem,
                          "int %u KB   psram %u KB\n%.2f V",
                          (unsigned)(Mem_FreeInternal() / 1024),
                          (unsigned)(ESP.getFreePsram() / 1024),
                          BAT_Get_Volts());

    // Network / fetch state. Reads a plain struct copy - no LVGL call
    // ever happens on the network task, and nothing here blocks.
    NetStatus n = NetTask_Status();
    if (!n.online) {
        lv_obj_set_style_text_color(lbl_hint, lv_color_hex(0x90A4AE), 0);
        lv_label_set_text(lbl_hint, LV_SYMBOL_WIFI "  connecting...");
    } else if (n.sat_count == 0) {
        lv_obj_set_style_text_color(lbl_hint, lv_color_hex(0x90A4AE), 0);
        lv_label_set_text(lbl_hint, LV_SYMBOL_WIFI "  fetching satellites...");
    } else {
        uint32_t age = Store_SatAgeMs();
        lv_obj_set_style_text_color(lbl_hint,
            n.last_fetch_ok ? lv_color_hex(0x4FC3F7) : lv_color_hex(0xFFB74D), 0);
        lv_label_set_text_fmt(lbl_hint,
                              LV_SYMBOL_WIFI "  %u satellites   %us ago\n"
                              "api budget %u/100",
                              n.sat_count,
                              (unsigned)(age == UINT32_MAX ? 0 : age / 1000),
                              n.transactions);
    }
}
