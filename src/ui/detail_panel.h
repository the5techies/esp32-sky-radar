/******************************************************************
 *  Sky Radar - object detail panel
 *  File: src/ui/detail_panel.h
 *
 *  A translucent overlay that appears when a blip is tapped. It is a
 *  CHILD of the screen rather than a separate screen, so the radar keeps
 *  running and animating behind it - that is what makes the device read
 *  as a live instrument rather than a form.
 *
 *  Layout is a title plus up to six label/value rows. Both screens use
 *  the same panel; they differ only in which rows they fill.
 *
 *  LVGL thread only.
 ******************************************************************/

#pragma once

#include <lvgl.h>
#include <stdint.h>

#define DETAIL_MAX_ROWS 6

class DetailPanel {
public:
    // Creates the panel hidden, as a child of `parent`.
    void create(lv_obj_t *parent);

    void setTitle(const char *title, const char *subtitle, lv_color_t accent);

    // Rows are re-stated every refresh; unused ones are hidden.
    void beginRows();
    void addRow(const char *label, const char *value);
    void endRows();

    void show();
    void hide();
    bool visible() const { return is_visible; }

    lv_obj_t *obj() { return panel; }

private:
    lv_obj_t *panel     = nullptr;
    lv_obj_t *lbl_title = nullptr;
    lv_obj_t *lbl_sub   = nullptr;
    lv_obj_t *lbl_key[DETAIL_MAX_ROWS]  = { nullptr };
    lv_obj_t *lbl_val[DETAIL_MAX_ROWS]  = { nullptr };

    int  row_i      = 0;
    bool is_visible = false;
};
