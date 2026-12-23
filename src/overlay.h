#pragma once
#include <lvgl.h>

// Pop-up panels (settings, alerts, details...) over a darkened page. Drawing the page again
// behind a panel takes a third of a second, so instead: the panel is drawn first, the picture
// already on the screen is darkened around it, and a copy of the page puts it back on closing.
// The panel is still an ordinary full-screen LVGL object, so anything that changes while it's
// open is drawn in the usual way.

static const lv_opa_t OVERLAY_OPA = LV_OPA_60;   // how dark the page goes

void overlay_begin(bool quick);          // before making the panel; false: let LVGL draw it all
void overlay_show(lv_obj_t *backdrop);   // once it's made. Its first child is the card
void overlay_close(lv_obj_t *backdrop);  // deletes it, a moment later
void overlay_changed(const lv_area_t *a);   // something is about to be redrawn
