/******************************************************************
 *  Sky Radar - object detail panel
 *  File: src/ui/detail_panel.cpp
 ******************************************************************/

#include "detail_panel.h"
#include "theme.h"
#include "../config/config.h"

#include <stdio.h>

// The panel sits low on the disc so it covers as little of the sky as
// possible. Round panel: at this height the visible width is ~430 px.
#define PANEL_W   400
#define PANEL_H   186
#define PANEL_Y    96

void DetailPanel::create(lv_obj_t *parent) {
    panel = lv_obj_create(parent);
    lv_obj_set_size(panel, PANEL_W, PANEL_H);
    lv_obj_align(panel, LV_ALIGN_CENTER, 0, PANEL_Y);

    lv_obj_set_style_bg_color(panel, lv_color_hex(0x0C121C), 0);
    lv_obj_set_style_bg_opa(panel, LV_OPA_90, 0);      // sky still visible behind
    lv_obj_set_style_radius(panel, 18, 0);
    lv_obj_set_style_border_color(panel, lv_color_hex(0x24425C), 0);
    lv_obj_set_style_border_width(panel, 1, 0);
    lv_obj_set_style_pad_all(panel, 12, 0);
    lv_obj_clear_flag(panel, LV_OBJ_FLAG_SCROLLABLE);

    // Not clickable: taps must reach the sky view underneath so that
    // tapping away dismisses the panel.
    lv_obj_clear_flag(panel, LV_OBJ_FLAG_CLICKABLE);

    lbl_title = lv_label_create(panel);
    lv_obj_set_style_text_font(lbl_title, &lv_font_montserrat_22, 0);
    lv_obj_set_style_text_color(lbl_title, COL_INK, 0);
    lv_obj_align(lbl_title, LV_ALIGN_TOP_LEFT, 2, 0);
    lv_label_set_text(lbl_title, "");

    lbl_sub = lv_label_create(panel);
    lv_obj_set_style_text_font(lbl_sub, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(lbl_sub, COL_INK_MUTED, 0);
    lv_obj_align(lbl_sub, LV_ALIGN_TOP_LEFT, 2, 26);
    lv_label_set_text(lbl_sub, "");

    // Two columns of three rows.
    for (int i = 0; i < DETAIL_MAX_ROWS; i++) {
        int col = i % 2;
        int row = i / 2;
        int x = col ? PANEL_W / 2 - 10 : 2;
        int y = 50 + row * 30;

        lbl_key[i] = lv_label_create(panel);
        lv_obj_set_style_text_font(lbl_key[i], &lv_font_montserrat_12, 0);
        lv_obj_set_style_text_color(lbl_key[i], COL_INK_MUTED, 0);
        lv_obj_align(lbl_key[i], LV_ALIGN_TOP_LEFT, x, y);
        lv_label_set_text(lbl_key[i], "");

        lbl_val[i] = lv_label_create(panel);
        lv_obj_set_style_text_font(lbl_val[i], &lv_font_montserrat_16, 0);
        lv_obj_set_style_text_color(lbl_val[i], COL_INK_DIM, 0);
        lv_obj_align(lbl_val[i], LV_ALIGN_TOP_LEFT, x, y + 12);
        lv_label_set_text(lbl_val[i], "");
    }

    lv_obj_add_flag(panel, LV_OBJ_FLAG_HIDDEN);
    is_visible = false;
}

void DetailPanel::setTitle(const char *title, const char *subtitle, lv_color_t accent) {
    if (!panel) return;
    lv_label_set_text(lbl_title, title ? title : "");
    lv_obj_set_style_text_color(lbl_title, accent, 0);
    lv_label_set_text(lbl_sub, subtitle ? subtitle : "");
}

void DetailPanel::beginRows() { row_i = 0; }

void DetailPanel::addRow(const char *label, const char *value) {
    if (!panel || row_i >= DETAIL_MAX_ROWS) return;
    lv_label_set_text(lbl_key[row_i], label ? label : "");
    lv_label_set_text(lbl_val[row_i], value ? value : "-");
    lv_obj_clear_flag(lbl_key[row_i], LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(lbl_val[row_i], LV_OBJ_FLAG_HIDDEN);
    row_i++;
}

void DetailPanel::endRows() {
    if (!panel) return;
    for (int i = row_i; i < DETAIL_MAX_ROWS; i++) {
        lv_obj_add_flag(lbl_key[i], LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(lbl_val[i], LV_OBJ_FLAG_HIDDEN);
    }
}

void DetailPanel::show() {
    if (!panel) return;
    lv_obj_clear_flag(panel, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(panel);
    is_visible = true;
}

void DetailPanel::hide() {
    if (!panel) return;
    lv_obj_add_flag(panel, LV_OBJ_FLAG_HIDDEN);
    is_visible = false;
}
