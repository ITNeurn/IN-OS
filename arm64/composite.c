// composite.c - dirty-region compositor
// Only repaints regions that have been invalidated since last frame.
// Idle frames (empty dirty list) write zero bytes to framebuffer.
#include "inOS.h"
#include "widget.h"

#define DIRTY_MAX 16

typedef struct { int x0, y0, x1, y1; } rect_t;

static rect_t g_dirty[DIRTY_MAX];
static int g_dirty_count = 0;
static int g_frames_drawn = 0;
static int g_idle_frames = 0;

void invalidate_rect(int x0, int y0, int x1, int y1) {
    if (x1 < x0) { int t=x0; x0=x1; x1=t; }
    if (y1 < y0) { int t=y0; y0=y1; y1=t; }
    // clip to screen
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= gui_fb_width())  x1 = gui_fb_width() - 1;
    if (y1 >= gui_fb_height()) y1 = gui_fb_height() - 1;
    if (x0 > x1 || y0 > y1) return;

    // merge with existing dirty rects (simple: add, cap at DIRTY_MAX)
    if (g_dirty_count >= DIRTY_MAX) {
        // overflow: collapse everything to full screen
        g_dirty_count = 1;
        g_dirty[0].x0 = 0; g_dirty[0].y0 = 0;
        g_dirty[0].x1 = gui_fb_width() - 1; g_dirty[0].y1 = gui_fb_height() - 1;
        return;
    }
    g_dirty[g_dirty_count].x0 = x0;
    g_dirty[g_dirty_count].y0 = y0;
    g_dirty[g_dirty_count].x1 = x1;
    g_dirty[g_dirty_count].y1 = y1;
    g_dirty_count++;
}

void invalidate_widget(widget_t *w) {
    int gx, gy;
    widget_global_pos(w, &gx, &gy);
    invalidate_rect(gx, gy, gx + w->w - 1, gy + w->h - 1);
}

static int rects_overlap(const rect_t *a, const rect_t *b) {
    return !(a->x1 < b->x0 || b->x1 < a->x0 ||
             a->y1 < b->y0 || b->y1 < a->y0);
}

// Returns 1 if rect r intersects any dirty rect
static int rect_intersects_dirty(int x0, int y0, int x1, int y1) {
    rect_t r = {x0, y0, x1, y1};
    for (int i = 0; i < g_dirty_count; i++) {
        if (rects_overlap(&r, &g_dirty[i])) return 1;
    }
    return 0;
}

// Draw a window only if it intersects any dirty rect
static void draw_window_if_dirty(widget_t *win) {
    int gx, gy;
    widget_global_pos(win, &gx, &gy);
    if (!rect_intersects_dirty(gx, gy, gx + win->w - 1, gy + win->h - 1)) return;
    if (win->draw) win->draw(win);
}

void composite_frame(void) {
    if (!gui_fb_ready()) return;
    if (g_dirty_count == 0) {
        g_idle_frames++;
        return;   // zero writes to framebuffer
    }
    // paint background over dirty regions only
    for (int i = 0; i < g_dirty_count; i++) {
        gui_fb_fill(g_dirty[i].x0, g_dirty[i].y0,
                     g_dirty[i].x1, g_dirty[i].y1, COLOR_BG);
    }
    // draw windows bottom to top, only if intersecting dirty
    for (int i = 0; i < wm_window_count(); i++) {
        draw_window_if_dirty(wm_window_at(i));
    }
    g_dirty_count = 0;
    g_frames_drawn++;
}

int composite_dirty_count(void) { return g_dirty_count; }
int composite_frames_drawn(void) { return g_frames_drawn; }
int composite_idle_frames(void) { return g_idle_frames; }
