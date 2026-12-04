// wm.c - window manager: create windows, draw chrome (title bar, border)
#include "inOS.h"
#include "widget.h"

#define WM_TITLE_H 20

// window user_data: holds title string
typedef struct {
    char title[64];
} window_data_t;

static window_data_t g_win_data[8];
static int g_win_data_idx = 0;

static void window_draw(widget_t *w) {
    int gx, gy;
    widget_global_pos(w, &gx, &gy);
    window_data_t *wd = (window_data_t *)w->user_data;

    // border
    gui_fb_fill(gx, gy, gx + w->w - 1, gy + w->h - 1, COLOR_WIN_BORDER);
    // client area (inside border)
    gui_fb_fill(gx + 1, gy + 1, gx + w->w - 2, gy + w->h - 2, COLOR_WIN_BG);
    // title bar
    gui_fb_fill(gx + 1, gy + 1, gx + w->w - 2, gy + WM_TITLE_H, COLOR_WIN_TITLE);
    // title text
    if (wd && wd->title[0]) {
        gui_fb_str(gx + 6, gy + 5, wd->title, COLOR_WIN_TEXT, COLOR_WIN_TITLE);
    }
    // client area background (below title)
    gui_fb_fill(gx + 1, gy + WM_TITLE_H + 1, gx + w->w - 2, gy + w->h - 2, COLOR_WIN_BG);

    // draw children
    for (int i = 0; i < w->child_count; i++) {
        if (w->children[i]->draw) w->children[i]->draw(w->children[i]);
    }
}

widget_t *wm_open_window(int x, int y, int w, int h, const char *title) {
    if (g_win_data_idx >= 8) return 0;
    window_data_t *wd = &g_win_data[g_win_data_idx++];
    int i = 0;
    while (title[i] && i < 63) { wd->title[i] = title[i]; i++; }
    wd->title[i] = 0;

    widget_t *win = widget_create("window", x, y, w, h);
    if (!win) return 0;
    win->user_data = wd;
    win->draw = window_draw;
    wm_push_window(win);
    return win;
}

void wm_render_all(void) {
    if (!gui_fb_ready()) return;
    // clear background
    gui_fb_fill(0, 0, gui_fb_width() - 1, gui_fb_height() - 1, COLOR_BG);
    // draw windows bottom to top
    for (int i = 0; i < wm_window_count(); i++) {
        widget_t *win = wm_window_at(i);
        if (win && win->draw) win->draw(win);
    }
}
