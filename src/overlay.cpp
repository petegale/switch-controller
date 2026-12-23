#include "overlay.h"
#include "board.h"
#include <lvgl_private.h>   // redraw requests by area
#include <Arduino.h>
#include <esp_heap_caps.h>
#include <string.h>

static enum { IDLE, BUILDING, OPEN, CLOSING } state = IDLE;
static bool usual = false;             // this panel is being left to LVGL
static bool reuse = false;             // opened straight from another panel: the page is already copied and dark
static lv_obj_t *owner = nullptr;      // the panel the copy belongs to
static uint16_t *page = nullptr;       // the copy, kept once made
static lv_area_t card;                 // where the panel's card is
static int W, H;
static uint16_t px[1024];              // one row, in fast memory: the screen's and the copy's own memory are slow

// Parts of the page redrawn since the copy was made: out of date in it
static lv_area_t stale[16];
static int n_stale = 0;
static bool all_stale = false;
static bool noting = false;

void overlay_changed(const lv_area_t *a) {
    if (!noting || all_stale) return;
    if (lv_area_get_width(a) >= W && lv_area_get_height(a) >= H) { all_stale = true; return; }
    for (int i = 0; i < n_stale; i++) {
        lv_area_t both;
        if (lv_area_intersect(&both, &stale[i], a)) { lv_area_join(&stale[i], &stale[i], a); return; }
    }
    if (n_stale == 16) all_stale = true;
    else stale[n_stale++] = *a;
}

static void quiet(bool on) { lv_display_enable_invalidation(NULL, !on); }

static void redraw(const lv_area_t *a) {
    bool was = noting;
    noting = false;
    lv_inv_area(NULL, a);
    noting = was;
}

static lv_area_t whole() { lv_area_t a; lv_area_set(&a, 0, 0, W - 1, H - 1); return a; }

// Work on part of one row
enum { COPY = 1, DARKEN = 2 };
static void do_row(uint16_t *screen, int y, int x1, int x2, int what) {
    int n = x2 - x1 + 1;
    if (n <= 0 || n > 1024) return;
    uint16_t *s = screen + y * W + x1, *p = page + y * W + x1;
    memcpy(px, what & COPY ? s : p, n * 2);
    if (what & COPY) memcpy(p, px, n * 2);
    if (!(what & DARKEN)) return;
    // Exactly as LVGL lays its black backdrop over a pixel, so the two match
    const uint32_t mix = (OVERLAY_OPA + 4) >> 3;
    for (int i = 0; i < n; i++) {
        uint32_t c = (px[i] | (uint32_t)px[i] << 16) & 0x7E0F81F;
        c = (((0 - c) * mix >> 5) + c) & 0x7E0F81F;
        px[i] = (uint16_t)(c >> 16 | c);
    }
    memcpy(s, px, n * 2);
}

// An area, leaving out the part under the card
static void around_card(uint16_t *screen, const lv_area_t &a, int what) {
    for (int y = a.y1; y <= a.y2; y++) {
        if (y < card.y1 || y > card.y2) { do_row(screen, y, a.x1, a.x2, what); continue; }
        do_row(screen, y, a.x1, LV_MIN(a.x2, card.x1 - 1), what);
        do_row(screen, y, LV_MAX(a.x1, card.x2 + 1), a.x2, what);
    }
}

static void draw_rows(int y1, int y2) {
    if (y1 > y2) return;
    lv_area_t a;
    lv_area_set(&a, card.x1, y1, card.x2, y2);
    redraw(&a);
    lv_refr_now(NULL);
}

// LVGL draws the whole page under a panel, even where the card hides it, which takes most of
// the time. So the page and backdrop are left out, except at the card's rounded corners.
static void draw_card(lv_obj_t *backdrop) {
    lv_obj_t *scr = lv_screen_active();
    int r = lv_obj_get_style_radius(lv_obj_get_child(backdrop, 0), 0) + 1;
    int top = LV_MIN(card.y1 + r, card.y2), bottom = LV_MAX(card.y2 - r, top);
    draw_rows(card.y1, top);
    quiet(true);
    lv_obj_set_style_bg_opa(backdrop, LV_OPA_TRANSP, 0);
    quiet(false);
    scr->flags = (lv_obj_flag_t)(scr->flags | LV_OBJ_FLAG_HIDDEN);   // directly: only for this drawing, nothing else should notice
    draw_rows(top + 1, bottom);
    scr->flags = (lv_obj_flag_t)(scr->flags & ~LV_OBJ_FLAG_HIDDEN);
    quiet(true);
    lv_obj_set_style_bg_opa(backdrop, OVERLAY_OPA, 0);
    quiet(false);
    draw_rows(bottom + 1, card.y2);
}

static void deleted(lv_event_t *e) {
    if (state == OPEN && lv_event_get_target(e) == owner) { state = IDLE; noting = false; owner = nullptr; }
}

void overlay_begin(bool quick) {
    W = lv_display_get_horizontal_resolution(NULL);
    H = lv_display_get_vertical_resolution(NULL);
    usual = true;
    if (!quick || state == OPEN || state == BUILDING || W > 1024 || !board_frame()) {
        if (state == CLOSING) { state = IDLE; noting = false; lv_obj_invalidate(lv_layer_top()); }
        return;
    }
    if (!page) page = (uint16_t *)heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
    if (!page) return;
    reuse = state == CLOSING && !all_stale;
    if (!reuse) {
        noting = false;
        if (state == CLOSING) { lv_area_t a = whole(); redraw(&a); }   // the copy is no use: draw the page again
        lv_refr_now(NULL);   // so what's on the screen is up to date
    }
    usual = false;
    state = BUILDING;
    quiet(true);
}

void overlay_show(lv_obj_t *backdrop) {
    if (usual) return;   // LVGL has it in hand
    lv_obj_update_layout(backdrop);
    quiet(false);
    uint16_t *screen = board_frame();
    lv_area_t before = card, all = whole();
    lv_obj_get_coords(lv_obj_get_child(backdrop, 0), &card);
    lv_area_intersect(&card, &card, &all);
    if (reuse) {
        around_card(screen, before, DARKEN);   // where the last card showed
    } else {
        n_stale = 0;
        all_stale = false;
        for (int y = card.y1; y <= card.y2; y++) do_row(screen, y, card.x1, card.x2, COPY);
    }
    draw_card(backdrop);
    if (!reuse) around_card(screen, all, COPY | DARKEN);
    owner = backdrop;
    lv_obj_add_event_cb(backdrop, deleted, LV_EVENT_DELETE, NULL);
    state = OPEN;
    noting = true;
}

// Put the page back, then redraw whatever changed meanwhile
static void restore(void *) {
    if (state != CLOSING) return;   // another panel has opened, or it's already done
    state = IDLE;
    noting = false;
    if (all_stale) { lv_area_t a = whole(); lv_inv_area(NULL, &a); return; }
    uint16_t *screen = board_frame();
    for (int y = 0; y < H; y++) {
        memcpy(px, page + y * W, W * 2);
        memcpy(screen + y * W, px, W * 2);
    }
    for (int i = 0; i < n_stale; i++) lv_inv_area(NULL, &stale[i]);
}

void overlay_close(lv_obj_t *backdrop) {
    if (state == OPEN && backdrop == owner) {
        lv_refr_now(NULL);   // anything waiting is drawn while the page is still dark
        lv_area_t now;
        lv_obj_get_coords(lv_obj_get_child(backdrop, 0), &now);
        lv_area_join(&card, &card, &now);
        lv_area_t all = whole();
        lv_area_intersect(&card, &card, &all);
        quiet(true);
        lv_obj_add_flag(backdrop, LV_OBJ_FLAG_HIDDEN);   // so deleting it redraws nothing
        quiet(false);
        owner = nullptr;
        state = CLOSING;
        lv_async_call(restore, NULL);   // not at once: it may be opening another panel
    }
    lv_obj_delete_async(backdrop);
}
